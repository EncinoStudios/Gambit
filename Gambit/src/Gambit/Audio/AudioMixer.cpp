#include "gbpch.h"

#include "Gambit/Audio/AudioMixer.h"

#include "Gambit/Audio/Internal/AudioStream.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace Gambit
{
	namespace
	{
		// Twice the voices: one that fades out keeps its slot for a few milliseconds.
		constexpr uint32_t SlotCount = 2 * MaxAudioVoices;
		constexpr uint32_t BlockFrames = 256;
		// How far a voice may be from where the simulation is before it jumps there (D-158).
		constexpr double MaxDrift = 0.1;
		// A sound that has a voice keeps it against one that is only a little louder.
		constexpr float KeepVoice = 1.1f;

		// A value that moves to its target over a fixed number of samples, so that no change is heard as a click.
		struct Smoothed
		{
			float Value = 0.0f;
			float Target = 0.0f;
			float Increment = 0.0f;
			uint32_t Remaining = 0;

			void Set(float target, uint32_t frames) noexcept
			{
				if (target == Target)
				{
					return;
				}
				Target = target;
				Remaining = frames;
				Increment = (target - Value) / static_cast<float>(frames);
			}

			float Next() noexcept
			{
				if (Remaining > 0)
				{
					Value = --Remaining == 0 ? Target : Value + Increment;
				}
				return Value;
			}

			[[nodiscard]] bool IsSilent() const noexcept { return Remaining == 0 && Value == 0.0f; }
		};

		// What the game's thread tells the mixer's about one voice.
		struct SlotCommand
		{
			bool Used = false;
			bool Release = false;    // fade out and give the slot back
			uint32_t Generation = 0; // of what the slot holds
			AudioBus Bus = AudioBus::SFX;
			float Left = 0.0f;
			float Right = 0.0f;
			double Step = 1.0;  // frames of the clip per frame of output, as heard
			double Clock = 1.0; // the same without the Doppler effect: how the simulation's time passes
		};

		struct Snapshot
		{
			std::array<SlotCommand, SlotCount> Slots;
			std::array<float, AudioBusCount> Buses{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
			bool Paused = false;
		};

		struct Slot
		{
			// Written by the game's thread while the slot is free, then only read.
			Ref<const AudioData> Clip;
			Ref<AudioStream> Stream; // of a streamed clip
			double StartFrame = 0.0;
			bool Loop = false;
			bool Downmix = false; // a stereo clip heard from one place

			// Of the mixer's thread.
			uint32_t Generation = 0;
			double Position = 0.0; // frames played, counted on through loops
			double Clock = 0.0;    // where the simulation would be at the same output frame
			Smoothed Left;
			Smoothed Right;
			bool Ended = false; // past the end of a sound that does not loop

			// From the mixer's thread to the game's.
			std::atomic<uint32_t> Finished{ 0 }; // the generation the mixer is done with
			std::atomic<uint32_t> Started{ 0 };  // the generation that Seconds belongs to
			std::atomic<double> Seconds{ 0.0 };  // where in the clip it is
		};

		// A voice as the game's thread knows it.
		struct Voice
		{
			uint32_t Slot = 0;
			uint32_t Serial = 0;
			const AudioData* Clip = nullptr;
			bool Loop = false;
			bool Spatial = false;
		};
	}

	struct AudioMixer::State
	{
		AudioMixerSettings Settings;
		uint32_t RampFrames = 1;

		ma_engine Engine{};
		std::array<ma_sound_group, AudioBusCount> Groups{};
		struct BusNode
		{
			ma_node_base Base; // first: miniaudio takes the address of the node for it
			State* Owner = nullptr;
			AudioBus Bus = AudioBus::Master;
			Smoothed Gain;
		};
		std::array<BusNode, AudioBusCount> Nodes{};
		bool EngineReady = false;
		uint32_t GroupCount = 0;
		uint32_t NodeCount = 0;

		std::array<Slot, SlotCount> Slots;

		// Three snapshots: the game writes one, the mixer reads one and the third is the newest that is complete.
		std::array<Snapshot, 3> Snapshots;
		static constexpr uint32_t Fresh = 4;
		std::atomic<uint32_t> Middle{ 1 };
		uint32_t Writing = 0;
		uint32_t Reading = 2;

		// Of the game's thread.
		std::map<AudioItemKey, Voice> Voices;
		std::array<SlotCommand, SlotCount> Commands;
		std::array<float, AudioBusCount> PlayerVolumes{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
		AudioMixerStats Stats;

		// Of the mixer's thread.
		float LimiterGain = 1.0f;
		float LimiterRelease = 0.0f;
		std::atomic<uint64_t> LimitedFrames{ 0 };

		// The streams to decode ahead; the lock is never taken by the mixer's thread.
		std::mutex StreamMutex;
		std::condition_variable StreamSignal;
		std::vector<Ref<AudioStream>> Streams;
		bool StreamStop = false;
		std::thread StreamThread;

		~State()
		{
			if (StreamThread.joinable())
			{
				{
					const std::lock_guard lock(StreamMutex);
					StreamStop = true;
				}
				StreamSignal.notify_all();
				StreamThread.join();
			}
			for (uint32_t index = 0; index < NodeCount; ++index)
			{
				ma_node_uninit(&Nodes[index].Base, nullptr);
			}
			for (uint32_t index = GroupCount; index > 0; --index)
			{
				ma_sound_group_uninit(&Groups[index - 1]);
			}
			if (EngineReady)
			{
				ma_engine_uninit(&Engine);
			}
		}

		[[nodiscard]] const Snapshot& Current() const noexcept { return Snapshots[Reading]; }

		void Publish()
		{
			Snapshot& snapshot = Snapshots[Writing];
			snapshot.Slots = Commands;
			Writing = Middle.exchange(Writing | Fresh, std::memory_order_acq_rel) & ~Fresh;
		}

		void Acquire() noexcept
		{
			if ((Middle.load(std::memory_order_acquire) & Fresh) != 0)
			{
				Reading = Middle.exchange(Reading, std::memory_order_acq_rel) & ~Fresh;
			}
		}

		void FillStreams()
		{
			std::vector<Ref<AudioStream>> streams;
			{
				const std::lock_guard lock(StreamMutex);
				streams = Streams;
			}
			for (const Ref<AudioStream>& stream : streams)
			{
				stream->Fill();
			}
		}

		void RunStreamThread()
		{
			std::unique_lock lock(StreamMutex);
			while (!StreamStop)
			{
				lock.unlock();
				FillStreams();
				lock.lock();
				// A ring holds more than half a second: there is time.
				StreamSignal.wait_for(lock, std::chrono::milliseconds(20), [this] { return StreamStop; });
			}
		}

		// ---- The game's thread ----

		void Reclaim()
		{
			for (uint32_t index = 0; index < SlotCount; ++index)
			{
				SlotCommand& command = Commands[index];
				Slot& slot = Slots[index];
				if (!command.Used || !command.Release
				    || slot.Finished.load(std::memory_order_acquire) != command.Generation)
				{
					continue;
				}
				command.Used = false;
				if (slot.Stream != nullptr)
				{
					const std::lock_guard lock(StreamMutex);
					std::erase(Streams, slot.Stream);
				}
				slot.Stream.reset();
				slot.Clip.reset();
			}
		}

		// Takes a free slot for a sound that plays from `time`; SlotCount when none is free.
		uint32_t Start(const AudioItem& item)
		{
			uint32_t index = 0;
			while (index < SlotCount && Commands[index].Used)
			{
				++index;
			}
			if (index == SlotCount)
			{
				return index; // the mixer has not run for long: the sound waits
			}
			Slot& slot = Slots[index];
			slot.Clip = item.Clip;
			slot.Loop = item.Loop;
			slot.Downmix = item.Spatial && item.Clip->Info.Channels > 1;
			slot.StartFrame = std::max(item.Time, 0.0) * item.Clip->Info.SampleRate;
			// A tick is rarely a whole number of frames; what only differs by rounding is one.
			if (std::abs(slot.StartFrame - std::round(slot.StartFrame)) < 1.0e-6)
			{
				slot.StartFrame = std::round(slot.StartFrame);
			}
			if (item.Clip->IsStreamed())
			{
				const auto first = static_cast<uint64_t>(slot.StartFrame);
				slot.Stream = CreateRef<AudioStream>(item.Clip, first > 0 ? first - 1 : 0, item.Loop);
				slot.Stream->Fill();
				const std::lock_guard lock(StreamMutex);
				Streams.push_back(slot.Stream);
			}
			SlotCommand& command = Commands[index];
			const uint32_t generation = command.Generation + 1;
			command = {};
			command.Used = true;
			command.Generation = generation;
			++Stats.VoicesStarted;
			return index;
		}

		// Whether the mixer is too far from where the simulation has the sound.
		[[nodiscard]] bool HasDrifted(const Voice& voice, const AudioItem& item) const
		{
			const Slot& slot = Slots[voice.Slot];
			if (slot.Started.load(std::memory_order_acquire) != Commands[voice.Slot].Generation)
			{
				return false; // the mixer has not got to it yet
			}
			double difference = std::abs(slot.Seconds.load(std::memory_order_relaxed) - item.Time);
			if (item.Loop)
			{
				const double length = item.Clip->GetLoopEndSeconds() - item.Clip->GetLoopStartSeconds();
				difference = std::fmod(difference, length);
				difference = std::min(difference, length - difference);
			}
			return difference > MaxDrift;
		}

		// ---- The mixer's thread ----

		// The samples (two channels) of the `frame`-th frame of a voice's playback; false when there is none (yet).
		static bool ReadFrame(const Slot& slot, uint64_t frame, float* sample) noexcept
		{
			if (slot.Stream != nullptr)
			{
				return slot.Stream->Read(frame, sample);
			}
			const AudioData& clip = *slot.Clip;
			const uint64_t at = GetAudioClipFrame(clip, frame, slot.Loop);
			const uint64_t channels = clip.Info.Channels;
			if ((at + 1) * channels > clip.Samples.size())
			{
				return false;
			}
			sample[0] = clip.Samples[at * channels];
			sample[1] = clip.Samples[at * channels + channels - 1];
			return true;
		}

		static bool IsOver(const Slot& slot, uint64_t frame) noexcept
		{
			if (slot.Stream != nullptr)
			{
				float sample[2];
				return slot.Stream->IsComplete() && !slot.Stream->Read(frame, sample);
			}
			return !slot.Loop && frame >= slot.Clip->Info.FrameCount;
		}

		void MixVoice(Slot& slot, const SlotCommand& command, bool paused, float* output, uint32_t frames) noexcept
		{
			const bool silent = command.Release || paused;
			slot.Left.Set(silent ? 0.0f : command.Left, RampFrames);
			slot.Right.Set(silent ? 0.0f : command.Right, RampFrames);
			for (uint32_t index = 0; index < frames; ++index)
			{
				// A paused sound holds its place once it has faded out.
				if (slot.Ended || (silent && slot.Left.IsSilent() && slot.Right.IsSilent()))
				{
					return;
				}
				const auto frame = static_cast<uint64_t>(slot.Position);
				const float t = static_cast<float>(slot.Position - static_cast<double>(frame));
				float samples[4][2];
				if (!ReadFrame(slot, frame, samples[1]))
				{
					slot.Ended = IsOver(slot, frame);
					return; // the end, or a stream that is behind: it waits
				}
				float value[2] = { samples[1][0], samples[1][1] };
				if (t > 0.0f)
				{
					// Catmull-Rom between the second and the third of four frames.
					if (frame == 0 || !ReadFrame(slot, frame - 1, samples[0]))
					{
						std::copy_n(samples[1], 2, samples[0]);
					}
					if (!ReadFrame(slot, frame + 1, samples[2]))
					{
						std::copy_n(samples[1], 2, samples[2]);
					}
					if (!ReadFrame(slot, frame + 2, samples[3]))
					{
						std::copy_n(samples[2], 2, samples[3]);
					}
					for (int channel = 0; channel < 2; ++channel)
					{
						const float p0 = samples[0][channel];
						const float p1 = samples[1][channel];
						const float p2 = samples[2][channel];
						const float p3 = samples[3][channel];
						value[channel] = p1
							+ 0.5f * t
								* (p2 - p0
						           + t * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + t * (3.0f * (p1 - p2) + p3 - p0)));
					}
				}
				if (slot.Downmix)
				{
					value[0] = value[1] = 0.5f * (value[0] + value[1]);
				}
				output[index * 2] += value[0] * slot.Left.Next();
				output[index * 2 + 1] += value[1] * slot.Right.Next();
				slot.Position += command.Step;
				slot.Clock += command.Clock;
			}
		}

		void MixBus(BusNode& node, float* output, uint32_t frames) noexcept
		{
			const Snapshot& snapshot = Current();
			std::fill_n(output, static_cast<size_t>(frames) * Channels, 0.0f);
			for (uint32_t index = 0; index < SlotCount; ++index)
			{
				const SlotCommand& command = snapshot.Slots[index];
				if (!command.Used || command.Bus != node.Bus)
				{
					continue;
				}
				Slot& slot = Slots[index];
				if (slot.Finished.load(std::memory_order_relaxed) == command.Generation)
				{
					continue;
				}
				if (slot.Generation != command.Generation)
				{
					slot.Generation = command.Generation;
					slot.Position = slot.StartFrame;
					slot.Clock = slot.StartFrame;
					slot.Left = {};
					slot.Right = {};
					slot.Ended = false;
				}
				MixVoice(slot, command, snapshot.Paused, output, frames);
				const AudioData& clip = *slot.Clip;
				const auto whole = static_cast<uint64_t>(slot.Position);
				const auto clock = static_cast<uint64_t>(slot.Clock);
				const double wrapped = static_cast<double>(GetAudioClipFrame(clip, clock, slot.Loop))
					+ (slot.Clock - static_cast<double>(clock));
				slot.Seconds.store(wrapped / clip.Info.SampleRate, std::memory_order_relaxed);
				slot.Started.store(command.Generation, std::memory_order_release);
				if (slot.Stream != nullptr && whole > 0)
				{
					slot.Stream->Discard(whole - 1);
				}
				if (command.Release && slot.Left.IsSilent() && slot.Right.IsSilent())
				{
					// The slot is the game's from here on: nothing of it is touched again.
					slot.Finished.store(command.Generation, std::memory_order_release);
				}
			}
			const float target = node.Bus == AudioBus::Master
				? snapshot.Buses[0]
				: snapshot.Buses[static_cast<size_t>(node.Bus)] * snapshot.Buses[0];
			node.Gain.Set(target, RampFrames);
			for (uint32_t index = 0; index < frames; ++index)
			{
				const float gain = node.Gain.Next();
				output[index * 2] *= gain;
				output[index * 2 + 1] *= gain;
			}
		}

		static void ProcessBus(
			ma_node* node, const float** /*input*/, ma_uint32* /*inputFrames*/, float** output, ma_uint32* outputFrames)
		{
			auto* bus = reinterpret_cast<BusNode*>(node);
			bus->Owner->MixBus(*bus, output[0], *outputFrames);
		}

		// A peak limiter without look-ahead: the gain drops at once and comes back in about 100 ms.
		void Limit(float* output, uint32_t frames) noexcept
		{
			for (uint32_t index = 0; index < frames; ++index)
			{
				float* frame = output + index * 2;
				const float peak = std::max(std::abs(frame[0]), std::abs(frame[1]));
				LimiterGain += (1.0f - LimiterGain) * LimiterRelease;
				if (peak * LimiterGain > LimiterCeiling)
				{
					LimiterGain = LimiterCeiling / peak;
				}
				if (peak > LimiterCeiling)
				{
					LimitedFrames.fetch_add(1, std::memory_order_relaxed);
				}
				frame[0] = std::clamp(frame[0] * LimiterGain, -LimiterCeiling, LimiterCeiling);
				frame[1] = std::clamp(frame[1] * LimiterGain, -LimiterCeiling, LimiterCeiling);
			}
		}

		Result<void> Initialize()
		{
			ma_engine_config config = ma_engine_config_init();
			config.noDevice = MA_TRUE;
			config.channels = Channels;
			config.sampleRate = Settings.SampleRate;
			if (ma_engine_init(&config, &Engine) != MA_SUCCESS)
			{
				return Error("the audio engine cannot be made");
			}
			EngineReady = true;
			constexpr ma_uint32 GroupFlags = MA_SOUND_FLAG_NO_PITCH | MA_SOUND_FLAG_NO_SPATIALIZATION;
			for (uint32_t index = 0; index < AudioBusCount; ++index)
			{
				// Master comes first: the other buses play into it.
				if (ma_sound_group_init(&Engine, GroupFlags, index == 0 ? nullptr : &Groups[0], &Groups[index])
				    != MA_SUCCESS)
				{
					return Error("an audio bus cannot be made");
				}
				++GroupCount;
			}
			static const ma_node_vtable VTable = { &State::ProcessBus, nullptr, 0, 1, 0 };
			const ma_uint32 outputChannels[] = { Channels };
			ma_node_config node = ma_node_config_init();
			node.vtable = &VTable;
			node.pOutputChannels = outputChannels;
			for (uint32_t index = 0; index < AudioBusCount; ++index)
			{
				BusNode& bus = Nodes[index];
				bus.Owner = this;
				bus.Bus = static_cast<AudioBus>(index);
				bus.Gain.Value = bus.Gain.Target = 1.0f;
				if (ma_node_init(ma_engine_get_node_graph(&Engine), &node, nullptr, &bus.Base) != MA_SUCCESS)
				{
					return Error("an audio bus cannot be made");
				}
				++NodeCount;
				if (ma_node_attach_output_bus(&bus.Base, 0, &Groups[index], 0) != MA_SUCCESS)
				{
					return Error("an audio bus cannot be connected");
				}
			}
			return {};
		}
	};

	Result<Scope<AudioMixer>> AudioMixer::Create(const AudioMixerSettings& settings)
	{
		if (settings.SampleRate < 8000 || settings.SampleRate > 384000)
		{
			return Error::Format("an output rate of {} Hz is not from 8000 to 384000", settings.SampleRate);
		}
		if (settings.MaxVoices < 1 || settings.MaxVoices > MaxAudioVoices)
		{
			return Error::Format("{} voices are not from 1 to {}", settings.MaxVoices, MaxAudioVoices);
		}
		Scope<State> state = CreateScope<State>();
		state->Settings = settings;
		state->RampFrames = std::max(static_cast<uint32_t>(static_cast<float>(settings.SampleRate) * RampSeconds), 1u);
		state->LimiterRelease = 1.0f - std::exp(-1.0f / (0.1f * static_cast<float>(settings.SampleRate)));
		if (Result<void> initialized = state->Initialize(); !initialized)
		{
			return initialized.GetError();
		}
		if (settings.StreamThread)
		{
			state->StreamThread = std::thread([raw = state.get()] { raw->RunStreamThread(); });
		}
		return Scope<AudioMixer>(new AudioMixer(std::move(state)));
	}

	AudioMixer::AudioMixer(Scope<State> state)
		: m_State(std::move(state))
	{}

	AudioMixer::~AudioMixer() = default;

	uint32_t AudioMixer::GetSampleRate() const noexcept
	{
		return m_State->Settings.SampleRate;
	}

	AudioMixerStats AudioMixer::GetStats() const noexcept
	{
		AudioMixerStats stats = m_State->Stats;
		stats.LimitedFrames = m_State->LimitedFrames.load(std::memory_order_relaxed);
		return stats;
	}

	void AudioMixer::SetPlayerVolume(AudioBus bus, float volume)
	{
		m_State->PlayerVolumes[static_cast<size_t>(bus)] = volume >= 0.0f ? std::min(volume, MaxAudioVolume) : 0.0f;
	}

	void AudioMixer::Update(const AudioScene& scene)
	{
		State& state = *m_State;
		state.Reclaim();

		// Which sounds get a voice: by priority, then by how loud they are heard.
		struct Candidate
		{
			const AudioItem* Item = nullptr;
			float Left = 0.0f;
			float Right = 0.0f;
			float Loudness = 0.0f;
		};
		std::vector<Candidate> candidates;
		candidates.reserve(scene.Items.size());
		for (const AudioItem& item : scene.Items)
		{
			Candidate candidate;
			candidate.Item = &item;
			float gain = item.Gain * item.Clip->Gain;
			AudioPan pan;
			if (item.Spatial)
			{
				gain *= scene.Listener.Volume
					* ComputeDistanceGain(item.Distance, glm::distance(scene.Listener.Position, item.Position));
				pan = ComputePan(scene.Listener, item.Position);
			}
			else
			{
				gain *= scene.Listener.Volume;
			}
			candidate.Left = gain * pan.Left;
			candidate.Right = gain * pan.Right;
			candidate.Loudness = gain * scene.BusVolumes[static_cast<size_t>(item.Bus)]
				* (state.Voices.contains(item.Key) ? KeepVoice : 1.0f);
			candidates.push_back(candidate);
		}
		const size_t audible = std::min<size_t>(candidates.size(), state.Settings.MaxVoices);
		std::partial_sort(
			candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(audible), candidates.end(),
			[](const Candidate& a, const Candidate& b) {
				if (a.Item->Priority != b.Item->Priority)
				{
					return a.Item->Priority > b.Item->Priority;
				}
				if (a.Loudness != b.Loudness)
				{
					return a.Loudness > b.Loudness;
				}
				return a.Item->Key < b.Item->Key;
			});

		std::map<AudioItemKey, Voice> voices;
		for (size_t index = 0; index < audible; ++index)
		{
			const Candidate& candidate = candidates[index];
			const AudioItem& item = *candidate.Item;
			Voice voice;
			const auto found = state.Voices.find(item.Key);
			const bool goesOn = found != state.Voices.end() && found->second.Serial == item.Serial
				&& found->second.Clip == item.Clip.get() && found->second.Loop == item.Loop
				&& found->second.Spatial == item.Spatial && !state.HasDrifted(found->second, item);
			if (goesOn)
			{
				voice = found->second;
				state.Voices.erase(found);
			}
			else
			{
				voice.Slot = state.Start(item);
				if (voice.Slot == SlotCount)
				{
					continue;
				}
				voice.Serial = item.Serial;
				voice.Clip = item.Clip.get();
				voice.Loop = item.Loop;
				voice.Spatial = item.Spatial;
			}
			SlotCommand& command = state.Commands[voice.Slot];
			command.Bus = item.Bus;
			command.Left = candidate.Left;
			command.Right = candidate.Right;
			command.Clock = static_cast<double>(item.Pitch) * item.Clip->Info.SampleRate / state.Settings.SampleRate;
			command.Step = command.Clock * item.Doppler;
			voices.emplace(item.Key, voice);
		}
		// What is left of the old voices ends.
		for (const auto& [key, voice] : state.Voices)
		{
			state.Commands[voice.Slot].Release = true;
		}
		state.Voices = std::move(voices);
		state.Stats.Voices = static_cast<uint32_t>(state.Voices.size());
		state.Stats.Silenced = static_cast<uint32_t>(scene.Items.size() - audible);

		Snapshot& snapshot = state.Snapshots[state.Writing];
		for (size_t bus = 0; bus < AudioBusCount; ++bus)
		{
			snapshot.Buses[bus] = scene.BusVolumes[bus] * state.PlayerVolumes[bus];
		}
		snapshot.Paused = scene.Paused;
		state.Publish();
	}

	void AudioMixer::Render(float* output, uint32_t frames)
	{
		State& state = *m_State;
		state.Acquire();
		for (uint32_t done = 0; done < frames;)
		{
			const uint32_t block = std::min(frames - done, BlockFrames);
			if (!state.Settings.StreamThread)
			{
				state.FillStreams();
			}
			float* to = output + static_cast<size_t>(done) * Channels;
			ma_uint64 read = 0;
			if (ma_engine_read_pcm_frames(&state.Engine, to, block, &read) != MA_SUCCESS)
			{
				read = 0;
			}
			std::fill(to + read * Channels, to + static_cast<size_t>(block) * Channels, 0.0f);
			state.Limit(to, block);
			done += block;
		}
	}
}
