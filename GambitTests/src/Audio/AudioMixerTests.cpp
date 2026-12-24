#include <doctest/doctest.h>

#include "Audio/AudioWorldFixture.h"
#include "TestSupport.h"

#include "Gambit/Audio/AudioMixer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <thread>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr uint32_t Rate = 8000;
	constexpr uint32_t Ramp5ms = 40;     // 5 ms
	constexpr uint32_t TickFrames = 125; // 1/64 s

	Scope<AudioMixer> MakeMixer(uint32_t maxVoices = 64, bool streamThread = false)
	{
		AudioMixerSettings settings;
		settings.SampleRate = Rate;
		settings.MaxVoices = maxVoices;
		settings.StreamThread = streamThread;
		Result<Scope<AudioMixer>> mixer = AudioMixer::Create(settings);
		REQUIRE(mixer);
		return std::move(*mixer);
	}

	Ref<const AudioData>
	MakeClip(const std::vector<float>& samples, const Json& settings = Json::object(), uint32_t channels = 1)
	{
		LoadReport report;
		const AudioImportSettings import = ParseAudioImportSettings(settings, "Test.wav", report);
		Result<Ref<AudioClip>> clip = AudioClip::Parse(MakeWav(samples, Rate, channels), import, "Test.wav", report);
		REQUIRE(clip);
		return (*clip)->GetData();
	}

	Ref<const AudioData> Constant(float value = 0.5f, size_t frames = 8000)
	{
		return MakeClip(std::vector<float>(frames, value));
	}

	// Values that tell their own frame.
	std::vector<float> Staircase(size_t frames)
	{
		std::vector<float> samples(frames);
		for (size_t index = 0; index < frames; ++index)
		{
			samples[index] = static_cast<float>(index + 1) / 32768.0f;
		}
		return samples;
	}

	AudioItem Flat(Ref<const AudioData> clip, uint32_t id = 1)
	{
		AudioItem item;
		item.Key.Sound = id;
		item.Clip = std::move(clip);
		return item;
	}

	AudioScene SceneOf(std::initializer_list<AudioItem> items)
	{
		AudioScene scene;
		scene.Items = items;
		return scene;
	}

	struct Output
	{
		std::vector<float> Left;
		std::vector<float> Right;
	};

	void Render(AudioMixer& mixer, uint32_t frames, Output& output)
	{
		std::vector<float> samples(static_cast<size_t>(frames) * 2);
		mixer.Render(samples.data(), frames);
		for (uint32_t index = 0; index < frames; ++index)
		{
			output.Left.push_back(samples[index * 2]);
			output.Right.push_back(samples[index * 2 + 1]);
		}
	}

	Output Render(AudioMixer& mixer, uint32_t frames)
	{
		Output output;
		Render(mixer, frames, output);
		return output;
	}

	// The largest step from one sample to the next.
	float LargestStep(const std::vector<float>& samples, float before = 0.0f)
	{
		float largest = 0.0f;
		for (const float sample : samples)
		{
			largest = std::max(largest, std::abs(sample - before));
			before = sample;
		}
		return largest;
	}

	float Peak(const std::vector<float>& samples, size_t from = 0)
	{
		float peak = 0.0f;
		for (size_t index = from; index < samples.size(); ++index)
		{
			peak = std::max(peak, std::abs(samples[index]));
		}
		return peak;
	}

	// The level of a constant sound once its ramps are over.
	std::pair<float, float> Levels(const AudioScene& scene)
	{
		const Scope<AudioMixer> mixer = MakeMixer();
		mixer->Update(scene);
		const Output output = Render(*mixer, 200);
		return { output.Left.back(), output.Right.back() };
	}
}

TEST_CASE("Audio: the mixer renders the samples of a clip, each at its frame, by its pitch")
{
	const std::vector<float> samples = Staircase(2000);
	const Ref<const AudioData> clip = MakeClip(samples);
	for (const float pitch : { 1.0f, 2.0f, 0.5f })
	{
		const Scope<AudioMixer> mixer = MakeMixer();
		AudioItem item = Flat(clip);
		item.Pitch = pitch;
		mixer->Update(SceneOf({ item }));
		const Output output = Render(*mixer, 800);
		for (uint32_t index = Ramp5ms; index < 800; ++index)
		{
			const float expected = (static_cast<float>(index) * pitch + 1.0f) / 32768.0f;
			REQUIRE(output.Left[index] == doctest::Approx(expected).epsilon(1e-5));
			REQUIRE(output.Right[index] == output.Left[index]);
		}
		CHECK(mixer->GetStats().VoicesStarted == 1);
	}
	// From the middle, and past the end.
	const Scope<AudioMixer> mixer = MakeMixer();
	AudioItem item = Flat(clip);
	item.Time = 1500.0 / Rate;
	mixer->Update(SceneOf({ item }));
	const Output output = Render(*mixer, 800);
	CHECK(output.Left[100] == samples[1600]);
	CHECK(output.Left[499] == samples[1999]);
	CHECK(output.Left[500] == 0.0f);
	CHECK(Peak(output.Left, 500) == 0.0f);
}

TEST_CASE("Audio: loops are exact to the sample, decoded and across the seams of a stream")
{
	const std::vector<float> samples = Staircase(20000);
	// The loop is longer than the ring of a stream holds in one piece, and one is shorter than a block.
	for (const auto& [start, end] : { std::pair<uint64_t, uint64_t>{ 500, 18000 }, { 100, 150 } })
	{
		const Json loop = { { "LoopStart", start }, { "LoopEnd", end }, { "Streaming", false } };
		Json streamedSettings = loop;
		streamedSettings["Streaming"] = true;
		const Ref<const AudioData> decoded = MakeClip(samples, loop);
		const Ref<const AudioData> streamed = MakeClip(samples, streamedSettings);
		REQUIRE_FALSE(decoded->IsStreamed());
		REQUIRE(streamed->IsStreamed());
		std::array<Output, 2> outputs;
		for (size_t which = 0; which < 2; ++which)
		{
			const Scope<AudioMixer> mixer = MakeMixer();
			AudioItem item = Flat(which == 0 ? decoded : streamed);
			item.Loop = true;
			mixer->Update(SceneOf({ item }));
			// In pieces of all sizes, past the ring's size twice.
			for (uint32_t piece = 1; outputs[which].Left.size() < 70000; piece = piece * 3 % 1021 + 1)
			{
				Render(*mixer, piece, outputs[which]);
			}
		}
		REQUIRE(outputs[0].Left.size() == outputs[1].Left.size());
		for (size_t index = Ramp5ms; index < outputs[0].Left.size(); ++index)
		{
			const size_t frame = index < end ? index : start + (index - start) % (end - start);
			REQUIRE(outputs[0].Left[index] == decoded->Samples[frame]);
			REQUIRE(outputs[1].Left[index] == decoded->Samples[frame]);
		}
	}
}

TEST_CASE("Audio: distance models, directions and stereo clips give the gains of their formulas")
{
	const Ref<const AudioData> clip = Constant();
	const auto at = [&](glm::vec3 position, AudioDistanceModel model) {
		AudioItem item = Flat(clip);
		item.Spatial = true;
		item.Position = position;
		item.Distance = { model, 2.0f, 10.0f, 1.0f };
		return Levels(SceneOf({ item }));
	};
	const float middle = std::numbers::sqrt2_v<float> / 2.0f;
	for (const AudioDistanceModel model : { AudioDistanceModel::None, AudioDistanceModel::Inverse,
	                                        AudioDistanceModel::Linear, AudioDistanceModel::Exponential })
	{
		const float gain = 0.5f * ComputeDistanceGain({ model, 2.0f, 10.0f, 1.0f }, 6.0f);
		const auto [left, right] = at({ 6.0f, 0.0f, 0.0f }, model);
		CHECK(left == doctest::Approx(0.0f));
		CHECK(right == doctest::Approx(gain));
		const auto ahead = at({ 0.0f, 0.0f, -6.0f }, model);
		CHECK(ahead.first == doctest::Approx(gain * middle));
		CHECK(ahead.second == doctest::Approx(gain * middle));
		const auto behind = at({ -3.0f, 0.0f, 3.0f * std::numbers::sqrt3_v<float> }, model);
		const AudioPan pan = ComputePan({}, { -3.0f, 0.0f, 3.0f * std::numbers::sqrt3_v<float> });
		CHECK(behind.first == doctest::Approx(gain * pan.Left));
		CHECK(behind.second == doctest::Approx(gain * pan.Right));
	}

	// Not spatial: the clip as it is, stereo left and right; spatial: mixed down first.
	std::vector<float> stereo;
	for (int i = 0; i < 1000; ++i)
	{
		stereo.push_back(0.5f);
		stereo.push_back(-0.25f);
	}
	AudioItem item = Flat(MakeClip(stereo, Json::object(), 2));
	auto levels = Levels(SceneOf({ item }));
	CHECK(levels.first == doctest::Approx(0.5f));
	CHECK(levels.second == doctest::Approx(-0.25f));
	item.Spatial = true; // at the listener: no direction
	levels = Levels(SceneOf({ item }));
	CHECK(levels.first == doctest::Approx(0.125f * middle));
	CHECK(levels.second == doctest::Approx(0.125f * middle));
}

TEST_CASE("Audio: volumes of sounds, clips, listeners, buses and the player multiply")
{
	AudioItem item = Flat(MakeClip(std::vector<float>(8000, 0.5f), { { "Gain", 0.5 } }));
	item.Gain = 0.8f;
	item.Bus = AudioBus::Music;
	AudioScene scene = SceneOf({ item });
	scene.Listener.Volume = 0.5f;
	scene.BusVolumes = { 0.9f, 0.7f, 0.1f, 0.1f, 0.1f };
	CHECK(Levels(scene).first == doctest::Approx(0.5f * 0.5f * 0.8f * 0.5f * 0.7f * 0.9f));
	const Scope<AudioMixer> mixer = MakeMixer();
	mixer->SetPlayerVolume(AudioBus::Music, 0.5f);
	mixer->SetPlayerVolume(AudioBus::Master, 0.5f);
	mixer->Update(scene);
	CHECK(Render(*mixer, 200).Left.back() == doctest::Approx(0.5f * 0.5f * 0.8f * 0.5f * 0.7f * 0.9f * 0.25f));
}

TEST_CASE("Audio: starts, stops, jumps and changes of volume make no step larger than the ramp's")
{
	const Scope<AudioMixer> mixer = MakeMixer();
	const Ref<const AudioData> clip = Constant(0.5f);
	const float bound = 0.5f / Ramp5ms + 1.0e-4f;
	AudioItem item = Flat(clip);
	Output output;
	mixer->Update(SceneOf({ item }));
	Render(*mixer, 100, output); // start
	item.Gain = 0.2f;
	mixer->Update(SceneOf({ item }));
	Render(*mixer, 100, output); // volume
	item.Gain = 1.0f;
	item.Serial = 1;
	item.Time = 0.5;
	mixer->Update(SceneOf({ item }));
	Render(*mixer, 100, output); // seek
	AudioScene quiet = SceneOf({ item });
	quiet.BusVolumes[0] = 0.0f;
	quiet.Items[0].Time = 0.5 + 100.0 / Rate;
	mixer->Update(quiet);
	Render(*mixer, 100, output); // bus
	quiet.BusVolumes[0] = 1.0f;
	quiet.Items[0].Time = 0.5 + 200.0 / Rate;
	mixer->Update(quiet);
	Render(*mixer, 100, output);
	mixer->Update({});
	Render(*mixer, 100, output); // stop
	CHECK(LargestStep(output.Left) <= bound);
	CHECK(output.Left.back() == 0.0f);
	CHECK(output.Left[99] == doctest::Approx(0.5f));
	CHECK(mixer->GetStats().VoicesStarted == 2);
}

TEST_CASE("Audio: the limiter keeps what is too loud below full scale")
{
	const Scope<AudioMixer> mixer = MakeMixer();
	std::vector<float> square(8000);
	for (size_t index = 0; index < square.size(); ++index)
	{
		square[index] = (index / 37) % 2 == 0 ? 0.9f : -0.9f;
	}
	const Ref<const AudioData> clip = MakeClip(square);
	AudioScene scene;
	for (uint32_t id = 1; id <= 16; ++id)
	{
		AudioItem item = Flat(clip, id);
		item.Gain = 16.0f;
		scene.Items.push_back(item);
	}
	mixer->Update(scene);
	const Output loud = Render(*mixer, 4000);
	CHECK(Peak(loud.Left) <= AudioMixer::LimiterCeiling);
	CHECK(Peak(loud.Left) > 0.97f);
	// It lets go again.
	AudioItem quiet = Flat(Constant(0.25f), 100);
	mixer->Update(SceneOf({ quiet }));
	CHECK(Render(*mixer, 8000).Left.back() == doctest::Approx(0.25f).epsilon(0.001));
}

TEST_CASE("Audio: with more sounds than voices the ones that matter are heard, the others where they should be")
{
	const Scope<AudioMixer> mixer = MakeMixer(2);
	const Ref<const AudioData> loud = Constant(0.25f);
	const std::vector<float> samples = Staircase(8000);
	const Ref<const AudioData> stairs = MakeClip(samples);
	AudioItem first = Flat(loud, 1);
	AudioItem second = Flat(loud, 2);
	AudioItem third = Flat(stairs, 3);
	third.Gain = 0.5f;
	mixer->Update(SceneOf({ first, second, third }));
	CHECK(mixer->GetStats().Voices == 2);
	CHECK(mixer->GetStats().Silenced == 1);
	CHECK(Render(*mixer, 500).Left.back() == doctest::Approx(0.5f));

	// Priority beats loudness: it comes back where the simulation has it by now.
	third.Priority = 200;
	third.Time = 500.0 / Rate;
	first.Time = second.Time = 500.0 / Rate;
	mixer->Update(SceneOf({ first, second, third }));
	const Output output = Render(*mixer, 500);
	CHECK(output.Left[100] == doctest::Approx(0.25f + 0.5f * samples[600]));
	CHECK(mixer->GetStats().Voices == 2);
	CHECK(mixer->GetStats().VoicesStarted == 3);
}

TEST_CASE("Audio: a voice that is far from the simulation jumps there, one that is near goes on")
{
	const Scope<AudioMixer> mixer = MakeMixer();
	const std::vector<float> samples = Staircase(8000);
	AudioItem item = Flat(MakeClip(samples));
	mixer->Update(SceneOf({ item }));
	Render(*mixer, 800);
	item.Time = 0.15; // 0.05 s off
	mixer->Update(SceneOf({ item }));
	CHECK(Render(*mixer, 100).Left.back() == samples[899]);
	item.Time = 0.5;
	mixer->Update(SceneOf({ item }));
	CHECK(Render(*mixer, 100).Left.back() == samples[4099]);
	CHECK(mixer->GetStats().VoicesStarted == 2);
}

TEST_CASE("Audio: a paused simulation is silent and holds its sounds, also through single steps")
{
	const Scope<AudioMixer> mixer = MakeMixer();
	const std::vector<float> samples = Staircase(8000);
	AudioItem item = Flat(MakeClip(samples));
	AudioScene scene = SceneOf({ item });
	mixer->Update(scene);
	Render(*mixer, 800);
	scene.Paused = true;
	mixer->Update(scene);
	Render(*mixer, 100);
	CHECK(Peak(Render(*mixer, 800).Left) == 0.0f);
	for (int step = 0; step < 20; ++step) // far enough to jump, without a sound
	{
		scene.Items[0].Time += static_cast<double>(TickFrames) / Rate;
		mixer->Update(scene);
		CHECK(Peak(Render(*mixer, TickFrames).Left) == 0.0f);
	}
	scene.Paused = false;
	mixer->Update(scene);
	const float resumed = Render(*mixer, 100).Left.back();
	const float expected = samples[static_cast<size_t>(scene.Items[0].Time * Rate) + 99];
	CHECK(std::abs(resumed - expected) < 800.0f / 32768.0f); // within a tenth of a second
}

TEST_CASE("Audio: an approaching source is higher by the Doppler effect")
{
	std::vector<float> tone(16000);
	for (size_t index = 0; index < tone.size(); ++index)
	{
		tone[index] =
			static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 200.0 * static_cast<double>(index) / Rate));
	}
	const auto frequency = [&](float speed) {
		AudioWorldFixture fixture;
		const AssetHandle clip = fixture.AddClip("Tone.wav", tone, Json::object(), 1, Rate);
		Entity source = fixture.AddSource(clip);
		source.GetComponent<AudioSourceComponent>().Loop = true;
		source.GetComponent<AudioSourceComponent>().DistanceModel = AudioDistanceModel::None;
		source.GetComponent<TransformComponent>().Translation = { 0.0f, 0.0f, -100.0f };
		const Scope<AudioMixer> mixer = MakeMixer();
		AudioScene scene;
		Output output;
		for (int tick = 0; tick < 128; ++tick) // two seconds
		{
			source.GetComponent<TransformComponent>().Translation.z += speed * AudioWorldFixture::Step;
			fixture.Tick();
			ExtractAudioScene(fixture.Scene, scene);
			mixer->Update(scene);
			Render(*mixer, TickFrames, output);
		}
		int rising = 0;
		for (size_t index = Rate; index < output.Left.size(); ++index)
		{
			rising += output.Left[index - 1] < 0.0f && output.Left[index] >= 0.0f;
		}
		CHECK(mixer->GetStats().VoicesStarted == 1);
		return rising; // in one second
	};
	CHECK(std::abs(frequency(0.0f) - 200) <= 1);
	CHECK(std::abs(frequency(34.3f) - 222) <= 1); // 200 / 0.9
	CHECK(std::abs(frequency(-34.3f) - 182) <= 1);
}

TEST_CASE("Audio: the same simulation renders the same samples, whatever happens to its sources")
{
	const std::vector<float> samples = Staircase(12000);
	const auto run = [&] {
		AudioWorldFixture fixture;
		const AssetHandle clip = fixture.AddClip("Stairs.wav", samples, Json::object(), 1, Rate);
		const AssetHandle streamed = fixture.AddClip("Long.wav", samples, { { "Streaming", true } }, 1, Rate);
		Entity source = fixture.AddSource(clip);
		Entity other = fixture.AddSource(streamed, "Other");
		Entity parent = fixture.Scene.CreateEntity("Parent");
		parent.AddComponent<TransformComponent>().Translation = { 3.0f, 0.0f, 0.0f };
		source.GetComponent<AudioSourceComponent>().Loop = true;
		const Scope<AudioMixer> mixer = MakeMixer();
		AudioScene scene;
		Output output;
		ScopedLogCapture log;
		for (int tick = 0; tick < 120; ++tick)
		{
			if (tick == 10)
			{
				REQUIRE(fixture.Audio().PlayOneShot(clip, {}));
			}
			if (tick == 20)
			{
				REQUIRE(fixture.Scene.SetParent(source, parent));
			}
			if (tick == 30)
			{
				fixture.Scene.SetEnabled(source, false);
			}
			if (tick == 40)
			{
				fixture.Scene.SetEnabled(source, true);
				fixture.WriteClip("Long.wav", std::vector<float>(3000, 0.25f), 1, Rate);
				REQUIRE(fixture.Assets.ReloadAsset(streamed));
			}
			if (tick == 50)
			{
				fixture.Scene.DestroyEntity(source);
			}
			if (tick == 60)
			{
				fixture.Directory.WriteFile("Assets/Long.wav", "gone");
				static_cast<void>(fixture.Assets.ReloadAsset(streamed));
				fixture.Scene.DestroyEntity(other);
			}
			fixture.Tick();
			ExtractAudioScene(fixture.Scene, scene);
			mixer->Update(scene);
			Render(*mixer, TickFrames, output);
		}
		CHECK(Peak(std::vector<float>(output.Left.end() - 1000, output.Left.end())) == 0.0f);
		return output;
	};
	const Output first = run();
	const Output second = run();
	CHECK(Peak(first.Left) > 0.1f);
	CHECK(first.Left == second.Left);
	CHECK(first.Right == second.Right);
}

TEST_CASE("Audio: rendering on one thread while the game changes sounds on another")
{
	const std::vector<float> samples = Staircase(20000);
	const std::array<Ref<const AudioData>, 2> clips = { MakeClip(samples),
		                                                MakeClip(samples, { { "Streaming", true } }) };
	const Scope<AudioMixer> mixer = MakeMixer(8, true);
	std::atomic<bool> stop = false;
	std::atomic<float> peak = 0.0f;
	std::thread device([&] {
		std::vector<float> output(2 * 64);
		while (!stop.load())
		{
			mixer->Render(output.data(), 64);
			for (const float sample : output)
			{
				peak.store(std::max(peak.load(), std::abs(sample)));
			}
			std::this_thread::yield();
		}
	});
	for (uint32_t round = 0; round < 2000; ++round)
	{
		AudioScene scene;
		for (uint32_t index = 0; index < 12; ++index)
		{
			AudioItem item = Flat(clips[index % 2], round / 7 + index);
			item.Loop = index % 3 == 0;
			item.Priority = static_cast<int32_t>((round + index) % 5);
			item.Serial = round / 13;
			scene.Items.push_back(item);
		}
		scene.Paused = round % 97 > 90;
		mixer->Update(scene);
		if (round % 50 == 0)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	stop = true;
	device.join();
	CHECK(peak.load() <= AudioMixer::LimiterCeiling);
}

TEST_CASE("Audio: a mixer refuses rates and voices it cannot have")
{
	CHECK_FALSE(AudioMixer::Create({ .SampleRate = 100 }));
	CHECK_FALSE(AudioMixer::Create({ .MaxVoices = 0 }));
	CHECK_FALSE(AudioMixer::Create({ .MaxVoices = 1000 }));
}

TEST_CASE("Audio: a thousand sources and sixty-four voices (scale)" * doctest::test_suite("slow"))
{
	const auto milliseconds = [](std::chrono::steady_clock::time_point since) {
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
	};
	AudioWorldFixture fixture;
	const AssetHandle clip = fixture.AddClip("Clip.wav", std::vector<float>(8000, 0.01f), Json::object(), 1, Rate);
	for (int index = 0; index < 1000; ++index)
	{
		Entity source = fixture.AddSource(clip);
		source.GetComponent<AudioSourceComponent>().Loop = true;
		source.GetComponent<AudioSourceComponent>().Pitch = 1.0f + 0.001f * static_cast<float>(index % 7);
		source.GetComponent<TransformComponent>().Translation.x = static_cast<float>(index % 50);
	}
	fixture.Tick();

	AudioWorld& audio = fixture.Audio();
	auto start = std::chrono::steady_clock::now();
	for (int tick = 0; tick < 100; ++tick)
	{
		audio.Advance(fixture.Scene, AudioWorldFixture::Step);
	}
	const double advance = milliseconds(start) / 100;
	AudioScene scene;
	Result<Scope<AudioMixer>> created = AudioMixer::Create({ .SampleRate = 48000, .MaxVoices = 64 });
	REQUIRE(created);
	const Scope<AudioMixer> mixer = std::move(*created);
	start = std::chrono::steady_clock::now();
	for (int tick = 0; tick < 100; ++tick)
	{
		ExtractAudioScene(fixture.Scene, scene);
		mixer->Update(scene);
	}
	const double follow = milliseconds(start) / 100;
	std::vector<float> output(2 * 48000);
	start = std::chrono::steady_clock::now();
	mixer->Render(output.data(), 48000);
	const double render = milliseconds(start);
	CHECK(mixer->GetStats().Voices == 64);
	CHECK(mixer->GetStats().Silenced == 936);
	MESSAGE(
		"1000 sources: ", advance, " ms a tick in the simulation, ", follow,
		" ms to extract and update the mixer; 64 voices: ", render, " ms per second of 48 kHz output");
}
