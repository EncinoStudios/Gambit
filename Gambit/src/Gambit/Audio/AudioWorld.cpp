#include "gbpch.h"

#include "Gambit/Audio/AudioWorld.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Audio/AudioEvents.h"
#include "Gambit/ECS/Components/CoreComponents.h"
#include "Gambit/Math/DMath.h"
#include "Gambit/Renderer/Components/RenderComponents.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Gambit
{
	namespace
	{
		constexpr size_t MaxProblems = 100;

		double ClampFade(double seconds)
		{
			return std::isfinite(seconds) ? std::clamp(seconds, 0.0, static_cast<double>(MaxAudioFade)) : 0.0;
		}

		double ClampTime(double seconds)
		{
			return std::isfinite(seconds) && seconds > 0.0 ? seconds : 0.0;
		}

		bool IsPlayablePitch(float pitch)
		{
			return pitch > 0.0f && pitch <= MaxAudioPitch;
		}

		AudioRamp Settled(float value)
		{
			return { value, value, 0.0, 0.0 };
		}

		// Advances `time` by `delta` seconds of the clip; true when a sound that does not loop reached its end.
		bool AdvanceTime(const AudioData& clip, double& time, bool loop, double delta)
		{
			time = ClampTime(time) + delta;
			if (loop)
			{
				time = WrapAudioTime(clip, time);
				return false;
			}
			return time >= clip.GetDuration();
		}

		void HashRamp(Hasher& hasher, const AudioRamp& ramp)
		{
			hasher.UpdateValue(ramp.From);
			hasher.UpdateValue(ramp.To);
			hasher.UpdateValue(ramp.Duration);
			hasher.UpdateValue(ramp.Elapsed);
		}

		void HashVector(Hasher& hasher, const glm::vec3& value)
		{
			hasher.UpdateValue(value.x);
			hasher.UpdateValue(value.y);
			hasher.UpdateValue(value.z);
		}
	}

	float AudioRamp::Get() const noexcept
	{
		if (!IsRunning())
		{
			return To;
		}
		return From + (To - From) * static_cast<float>(Elapsed / Duration);
	}

	void AudioRamp::Start(float target, double seconds) noexcept
	{
		From = Get();
		To = target;
		Duration = ClampFade(seconds);
		Elapsed = 0.0;
		if (Duration == 0.0)
		{
			From = target;
		}
	}

	void AudioRamp::Advance(double seconds) noexcept
	{
		if (!IsRunning())
		{
			return;
		}
		Elapsed += seconds;
		// Arrived, also when the sum of the steps is a hair short of the duration.
		if (Elapsed >= Duration - 1.0e-9)
		{
			*this = Settled(To);
		}
	}

	double WrapAudioTime(const AudioData& clip, double seconds) noexcept
	{
		const double start = clip.GetLoopStartSeconds();
		const double end = clip.GetLoopEndSeconds();
		if (seconds < end)
		{
			return seconds;
		}
		return start + DMath::Fmod(seconds - start, end - start);
	}

	AudioWorld::AudioWorld(AssetManager* assets, const AudioSettings& settings)
		: m_Assets(assets), m_Settings(settings)
	{
		Reset();
	}

	Scope<IWorldResource> AudioWorld::Clone() const
	{
		return CreateScope<AudioWorld>(*this);
	}

	void AudioWorld::Reset()
	{
		m_Sources.clear();
		m_Sounds.clear();
		m_LastSound = 0;
		m_LastSerial = 0;
		const float volumes[AudioBusCount] = { m_Settings.MasterVolume, m_Settings.MusicVolume, m_Settings.SFXVolume,
			                                   m_Settings.VoiceVolume, m_Settings.UIVolume };
		for (size_t bus = 0; bus < AudioBusCount; ++bus)
		{
			m_Buses[bus] = Settled(volumes[bus]);
		}
		m_Listener = {};
		m_ListenerEntity = {};
		m_PreviousListener.reset();
		m_Problems.clear();
		m_Reported.clear();
	}

	bool AudioWorld::HashState(Hasher& hasher) const
	{
		const float volumes[AudioBusCount] = { m_Settings.MasterVolume, m_Settings.MusicVolume, m_Settings.SFXVolume,
			                                   m_Settings.VoiceVolume, m_Settings.UIVolume };
		bool changed = false;
		for (size_t bus = 0; bus < AudioBusCount; ++bus)
		{
			changed = changed || m_Buses[bus].IsRunning() || m_Buses[bus].To != volumes[bus];
		}
		if (!changed && m_Sources.empty() && m_Sounds.empty() && m_LastSound == 0)
		{
			return false;
		}
		hasher.UpdateValue(m_LastSound);
		hasher.UpdateValue(m_LastSerial);
		for (const AudioRamp& bus : m_Buses)
		{
			HashRamp(hasher, bus);
		}
		hasher.UpdateValue(static_cast<uint64_t>(m_Sources.size()));
		for (const auto& [entity, state] : m_Sources)
		{
			hasher.UpdateValue(entity.GetValue());
			hasher.UpdateValue(state.Serial);
			hasher.UpdateValue(state.Running);
			HashRamp(hasher, state.Fade);
			hasher.UpdateValue(state.FadeEnd);
		}
		hasher.UpdateValue(static_cast<uint64_t>(m_Sounds.size()));
		for (const AudioSound& sound : m_Sounds)
		{
			hasher.UpdateValue(sound.Id);
			hasher.UpdateValue(sound.Clip.GetValue());
			hasher.UpdateValue(sound.Time);
			hasher.UpdateValue(sound.Paused);
			hasher.UpdateValue(sound.Running);
			hasher.UpdateValue(sound.Music);
			hasher.UpdateValue(sound.Serial);
			hasher.UpdateValue(sound.Pitch);
			HashRamp(hasher, sound.Volume);
			HashRamp(hasher, sound.Fade);
			hasher.UpdateValue(sound.FadeEnd);
			hasher.UpdateValue(sound.Bus);
			hasher.UpdateValue(sound.Loop);
			hasher.UpdateValue(sound.Persist);
			hasher.UpdateValue(sound.Spatial);
			HashVector(hasher, sound.Position);
			hasher.UpdateValue(sound.Distance.Model);
			hasher.UpdateValue(sound.Distance.Min);
			hasher.UpdateValue(sound.Distance.Max);
			hasher.UpdateValue(sound.Distance.Rolloff);
			hasher.UpdateValue(sound.Priority);
		}
		return true;
	}

	Ref<const AudioData> AudioWorld::FindClip(UUID clip)
	{
		if (m_Assets != nullptr && m_Assets->Find(clip) != nullptr && m_Assets->GetType(clip) == AssetType::Audio)
		{
			if (const Ref<AudioClip> asset = m_Assets->GetAsset<AudioClip>(clip); asset != nullptr)
			{
				return asset->GetData();
			}
		}
		Report(std::format("the clip {} cannot be loaded", clip.ToString()));
		return nullptr;
	}

	void AudioWorld::Report(std::string problem)
	{
		if (m_Problems.size() < MaxProblems && m_Reported.insert(problem).second)
		{
			GB_CORE_WARN("audio: {}", problem);
			m_Problems.push_back(std::move(problem));
		}
	}

	// ---- Sources ----

	void AudioWorld::Play(World& world, Entity entity, float fade)
	{
		static_cast<void>(world);
		AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
		source.Playing = true;
		source.Time = 0.0;
		AudioSourceState& state = GetState(entity.GetUUID());
		state.Running = false;
		state.Serial = ++m_LastSerial;
		state.FadeEnd = AudioFadeEnd::Keep;
		state.Fade = Settled(1.0f);
		if (ClampFade(fade) > 0.0)
		{
			state.Fade = Settled(0.0f);
			state.Fade.Start(1.0f, fade);
		}
	}

	void AudioWorld::Stop(Entity entity, float fade)
	{
		AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
		AudioSourceState& state = GetState(entity.GetUUID());
		if (source.Playing && ClampFade(fade) > 0.0)
		{
			state.Fade.Start(0.0f, fade);
			state.FadeEnd = AudioFadeEnd::Stop;
			return;
		}
		source.Playing = false;
		source.Time = 0.0;
		state.Running = false;
		state.Serial = ++m_LastSerial;
		state.Fade = Settled(1.0f);
		state.FadeEnd = AudioFadeEnd::Keep;
	}

	void AudioWorld::Pause(Entity entity, float fade)
	{
		AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
		if (!source.Playing)
		{
			return;
		}
		AudioSourceState& state = GetState(entity.GetUUID());
		if (ClampFade(fade) > 0.0)
		{
			state.Fade.Start(0.0f, fade);
			state.FadeEnd = AudioFadeEnd::Pause;
			return;
		}
		source.Playing = false;
		state.Running = false;
		state.Fade = Settled(1.0f);
		state.FadeEnd = AudioFadeEnd::Keep;
	}

	void AudioWorld::Resume(Entity entity, float fade)
	{
		AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
		AudioSourceState& state = GetState(entity.GetUUID());
		state.FadeEnd = AudioFadeEnd::Keep;
		if (source.Playing)
		{
			state.Fade.Start(1.0f, fade); // back from a fade out
			return;
		}
		source.Playing = true;
		state.Running = false;
		state.Fade = Settled(1.0f);
		if (ClampFade(fade) > 0.0)
		{
			state.Fade = Settled(0.0f);
			state.Fade.Start(1.0f, fade);
		}
	}

	void AudioWorld::Seek(Entity entity, double seconds)
	{
		AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
		source.Time = ClampTime(seconds);
		AudioSourceState& state = GetState(entity.GetUUID());
		state.Running = false;
		state.Serial = ++m_LastSerial;
	}

	// ---- Sounds without an entity ----

	Result<uint32_t> AudioWorld::PlayOneShot(UUID clip, const AudioPlayOptions& options)
	{
		if (m_Sounds.size() >= MaxSounds)
		{
			return Error::Format("there are {} sounds without an entity already", MaxSounds);
		}
		if (FindClip(clip) == nullptr)
		{
			return Error::Format("the clip {} cannot be loaded", clip.ToString());
		}
		AudioSound sound;
		sound.Id = ++m_LastSound;
		sound.Serial = ++m_LastSerial;
		sound.Clip = clip;
		sound.Pitch = options.Pitch;
		sound.Volume = Settled(options.Volume);
		if (ClampFade(options.FadeIn) > 0.0)
		{
			sound.Fade = Settled(0.0f);
			sound.Fade.Start(1.0f, options.FadeIn);
		}
		sound.Bus = options.Bus;
		sound.Loop = options.Loop;
		sound.Persist = options.Persist;
		sound.Spatial = options.Position.has_value();
		sound.Position = options.Position.value_or(glm::vec3(0.0f));
		sound.PreviousPosition = sound.Position;
		sound.Distance = options.Distance;
		sound.Priority = options.Priority;
		m_Sounds.push_back(sound);
		return sound.Id;
	}

	Result<uint32_t> AudioWorld::PlayMusic(UUID clip, AudioPlayOptions options)
	{
		options.Bus = AudioBus::Music;
		// The piece that plays already goes on: a script may ask for it whenever a scene starts.
		for (const AudioSound& sound : m_Sounds)
		{
			if (sound.Music && sound.Clip == clip && sound.FadeEnd != AudioFadeEnd::Stop)
			{
				return sound.Id;
			}
		}
		std::vector<uint32_t> old;
		for (const AudioSound& sound : m_Sounds)
		{
			if (sound.Music)
			{
				old.push_back(sound.Id);
			}
		}
		const Result<uint32_t> started = PlayOneShot(clip, options);
		if (!started)
		{
			return started;
		}
		m_Sounds.back().Music = true;
		for (const uint32_t id : old)
		{
			StopSound(id, options.FadeIn);
		}
		return started;
	}

	AudioSound* AudioWorld::FindSound(uint32_t id) noexcept
	{
		const auto found = std::ranges::lower_bound(m_Sounds, id, {}, &AudioSound::Id);
		return found != m_Sounds.end() && found->Id == id ? &*found : nullptr;
	}

	void AudioWorld::StopSound(uint32_t id, float fade)
	{
		AudioSound* sound = FindSound(id);
		if (sound == nullptr)
		{
			return;
		}
		if (!sound->Paused && ClampFade(fade) > 0.0)
		{
			sound->Fade.Start(0.0f, fade);
			sound->FadeEnd = AudioFadeEnd::Stop;
			return;
		}
		m_Sounds.erase(m_Sounds.begin() + (sound - m_Sounds.data()));
	}

	void AudioWorld::PauseSound(uint32_t id, float fade)
	{
		AudioSound* sound = FindSound(id);
		if (sound == nullptr || sound->Paused)
		{
			return;
		}
		if (ClampFade(fade) > 0.0)
		{
			sound->Fade.Start(0.0f, fade);
			sound->FadeEnd = AudioFadeEnd::Pause;
			return;
		}
		sound->Paused = true;
		sound->Running = false;
		sound->Fade = Settled(1.0f);
		sound->FadeEnd = AudioFadeEnd::Keep;
	}

	void AudioWorld::ResumeSound(uint32_t id, float fade)
	{
		AudioSound* sound = FindSound(id);
		if (sound == nullptr)
		{
			return;
		}
		sound->FadeEnd = AudioFadeEnd::Keep;
		if (!sound->Paused)
		{
			sound->Fade.Start(1.0f, fade);
			return;
		}
		sound->Paused = false;
		sound->Running = false;
		sound->Fade = Settled(1.0f);
		if (ClampFade(fade) > 0.0)
		{
			sound->Fade = Settled(0.0f);
			sound->Fade.Start(1.0f, fade);
		}
	}

	void AudioWorld::SeekSound(uint32_t id, double seconds)
	{
		if (AudioSound* sound = FindSound(id); sound != nullptr)
		{
			sound->Time = ClampTime(seconds);
			sound->Running = false;
			sound->Serial = ++m_LastSerial;
		}
	}

	void AudioWorld::StopAll(World& world, std::optional<AudioBus> bus, float fade)
	{
		// Every bus plays into Master, so stopping it stops everything.
		const bool all = !bus || *bus == AudioBus::Master;
		for (const UUID uuid : world.GetEntityUUIDs())
		{
			Entity entity = world.TryGetEntity(uuid);
			const AudioSourceComponent* source = entity.TryGetComponent<AudioSourceComponent>();
			if (source != nullptr && source->Playing && (all || source->Bus == *bus))
			{
				Stop(entity, fade);
			}
		}
		std::vector<uint32_t> ids;
		for (const AudioSound& sound : m_Sounds)
		{
			if (all || sound.Bus == *bus)
			{
				ids.push_back(sound.Id);
			}
		}
		for (const uint32_t id : ids)
		{
			StopSound(id, fade);
		}
	}

	void AudioWorld::SetBusVolume(AudioBus bus, float volume, float fade)
	{
		m_Buses[static_cast<size_t>(bus)].Start(volume, fade);
	}

	// ---- The simulation ----

	void AudioWorld::Advance(World& world, double seconds)
	{
		for (AudioRamp& bus : m_Buses)
		{
			bus.Advance(seconds);
		}
		AdvanceSources(world, seconds);
		AdvanceSounds(world, seconds);
		UpdateListener(world, seconds);
	}

	void AudioWorld::AdvanceSources(World& world, double seconds)
	{
		// In the order of the UUIDs: the order of the events is state.
		std::vector<UUID> sources;
		for (const entt::entity handle : world.View<AudioSourceComponent>())
		{
			sources.push_back(world.GetRegistry().get<IDComponent>(handle).ID);
		}
		std::ranges::sort(sources);
		// Disabled sources are silent and start anew when they come back; destroyed ones are forgotten.
		std::erase_if(m_Sources, [&](auto& entry) {
			if (std::ranges::binary_search(sources, entry.first))
			{
				return false;
			}
			entry.second.Running = false;
			entry.second.PreviousPosition.reset();
			const Entity entity = world.TryGetEntity(entry.first);
			return !entity || !entity.HasComponent<AudioSourceComponent>();
		});

		for (const UUID uuid : sources)
		{
			Entity entity = world.TryGetEntity(uuid);
			AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
			const auto found = m_Sources.find(uuid);
			AudioSourceState& state = found != m_Sources.end() ? found->second : GetState(uuid);
			if (found == m_Sources.end())
			{
				state.Serial = ++m_LastSerial;
			}
			const auto silence = [&state] {
				state.Running = false;
				state.PreviousPosition.reset();
				state.Velocity = glm::vec3(0.0f);
			};
			if (!source.Playing)
			{
				silence();
				state.Fade = Settled(1.0f);
				state.FadeEnd = AudioFadeEnd::Keep;
				continue;
			}
			if (!source.Clip.IsValid())
			{
				silence();
				continue;
			}
			const Ref<const AudioData> clip = FindClip(source.Clip);
			const bool playable = IsPlayablePitch(source.Pitch) && source.Volume >= 0.0f
				&& source.Volume <= MaxAudioVolume && source.MinDistance > 0.0f
				&& source.MaxDistance >= source.MinDistance && source.Rolloff >= 0.0f && std::isfinite(source.Time);
			if (clip != nullptr && !playable)
			{
				Report(std::format(
					"entity '{}' ({}): its AudioSource does not play: the Pitch must be above 0 and at most {}, the "
					"Volume from 0 to {}, MinDistance above 0 and not above MaxDistance, Rolloff 0 or above and Time a "
					"number",
					entity.GetName(), uuid.ToString(), MaxAudioPitch, MaxAudioVolume));
			}
			if (clip == nullptr || !playable)
			{
				silence();
				continue;
			}
			if (source.Spatial)
			{
				const glm::vec3 position = world.ComputeWorldTransform(entity)[3];
				state.Velocity = state.PreviousPosition
					? (position - *state.PreviousPosition) / static_cast<float>(seconds)
					: glm::vec3(0.0f);
				state.PreviousPosition = position;
			}
			// Fades run from the tick they are asked for in: one that starts and one that stops at once cross over.
			state.Fade.Advance(seconds);
			// The tick a sound starts in is its beginning: it has not played yet.
			if (!state.Running)
			{
				state.Running = true;
				continue;
			}
			if (AdvanceTime(*clip, source.Time, source.Loop, seconds * static_cast<double>(source.Pitch)))
			{
				source.Playing = false;
				source.Time = 0.0;
				silence();
				state.Serial = ++m_LastSerial;
				state.Fade = Settled(1.0f);
				state.FadeEnd = AudioFadeEnd::Keep;
				world.Events<AudioFinishedEvent>().Emit({ .Entity = uuid, .Clip = source.Clip, .Sound = 0 });
				continue;
			}
			if (state.FadeEnd != AudioFadeEnd::Keep && !state.Fade.IsRunning())
			{
				source.Playing = false;
				if (state.FadeEnd == AudioFadeEnd::Stop)
				{
					source.Time = 0.0;
					state.Serial = ++m_LastSerial;
				}
				silence();
				state.Fade = Settled(1.0f);
				state.FadeEnd = AudioFadeEnd::Keep;
			}
		}
	}

	void AudioWorld::AdvanceSounds(World& world, double seconds)
	{
		std::erase_if(m_Sounds, [&](AudioSound& sound) {
			if (sound.Paused)
			{
				return false;
			}
			const Ref<const AudioData> clip = FindClip(sound.Clip);
			if (clip == nullptr)
			{
				return true; // removed while it played
			}
			sound.Velocity = sound.Running ? (sound.Position - sound.PreviousPosition) / static_cast<float>(seconds)
										   : glm::vec3(0.0f);
			sound.PreviousPosition = sound.Position;
			sound.Volume.Advance(seconds);
			sound.Fade.Advance(seconds);
			if (!sound.Running)
			{
				sound.Running = true;
				return false;
			}
			if (AdvanceTime(*clip, sound.Time, sound.Loop, seconds * static_cast<double>(sound.Pitch)))
			{
				world.Events<AudioFinishedEvent>().Emit({ .Entity = {}, .Clip = sound.Clip, .Sound = sound.Id });
				return true;
			}
			if (sound.FadeEnd != AudioFadeEnd::Keep && !sound.Fade.IsRunning())
			{
				if (sound.FadeEnd == AudioFadeEnd::Stop)
				{
					return true;
				}
				sound.Paused = true;
				sound.Running = false;
				sound.Fade = Settled(1.0f);
				sound.FadeEnd = AudioFadeEnd::Keep;
			}
			return false;
		});
	}

	void AudioWorld::UpdateListener(World& world, double seconds)
	{
		UUID listener;
		float volume = 1.0f;
		size_t listeners = 0;
		for (const entt::entity handle : world.View<AudioListenerComponent>())
		{
			const UUID uuid = world.GetRegistry().get<IDComponent>(handle).ID;
			++listeners;
			if (!listener.IsValid() || uuid < listener)
			{
				listener = uuid;
				volume = world.GetRegistry().get<AudioListenerComponent>(handle).Volume;
			}
		}
		if (listeners > 1)
		{
			Report(std::format("{} active AudioListeners: the one with the smallest UUID hears", listeners));
		}
		if (!listener.IsValid())
		{
			for (const entt::entity handle : world.View<CameraComponent>())
			{
				const UUID uuid = world.GetRegistry().get<IDComponent>(handle).ID;
				if (world.GetRegistry().get<CameraComponent>(handle).Primary
				    && (!listener.IsValid() || uuid < listener))
				{
					listener = uuid;
				}
			}
		}

		m_Listener = {};
		m_Listener.Volume = std::isfinite(volume) ? std::clamp(volume, 0.0f, MaxAudioVolume) : 0.0f;
		if (listener != m_ListenerEntity)
		{
			m_ListenerEntity = listener;
			m_PreviousListener.reset();
		}
		if (!listener.IsValid())
		{
			return;
		}
		const glm::mat4 transform = world.ComputeWorldTransform(world.TryGetEntity(listener));
		m_Listener.Position = transform[3];
		const glm::vec3 right = transform[0];
		if (const float length = glm::length(right); std::isfinite(length) && length > 1.0e-6f)
		{
			m_Listener.Right = right / length;
		}
		if (m_PreviousListener)
		{
			m_Listener.Velocity = (m_Listener.Position - *m_PreviousListener) / static_cast<float>(seconds);
		}
		m_PreviousListener = m_Listener.Position;
	}

	void AudioWorld::OnSceneLoad()
	{
		m_Sources.clear();
		std::erase_if(m_Sounds, [](const AudioSound& sound) { return !sound.Persist; });
		m_ListenerEntity = {};
		m_PreviousListener.reset();
	}

	const AudioSourceState* AudioWorld::FindSourceState(UUID entity) const
	{
		const auto found = m_Sources.find(entity);
		return found == m_Sources.end() ? nullptr : &found->second;
	}
}
