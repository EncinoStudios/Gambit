#include <doctest/doctest.h>

#include "Audio/AudioWorldFixture.h"
#include "TestSupport.h"

#include "Gambit/Audio/AudioSpatial.h"
#include "Gambit/Renderer/Components/RenderComponents.h"

#include <cmath>
#include <numbers>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	constexpr double Tick = 1.0 / 64.0;

	double TimeOf(Entity entity)
	{
		return entity.GetComponent<AudioSourceComponent>().Time;
	}

	bool IsPlaying(Entity entity)
	{
		return entity.GetComponent<AudioSourceComponent>().Playing;
	}
}

TEST_CASE("Audio: the time of a source advances with the tick by its pitch, and its end is an event")
{
	AudioWorldFixture fixture;
	// 10 ticks long.
	const AssetHandle clip = fixture.AddClip("Ten.wav", 1000);
	Entity source = fixture.AddSource(clip);
	Entity fast = fixture.AddSource(clip, "Fast");
	fast.GetComponent<AudioSourceComponent>().Pitch = 2.0f;

	// The tick a sound starts in is its beginning.
	fixture.Tick();
	CHECK(TimeOf(source) == 0.0);
	fixture.Tick(4);
	CHECK(TimeOf(source) == 4 * Tick);
	CHECK(TimeOf(fast) == 8 * Tick);
	fixture.Tick();
	CHECK_FALSE(IsPlaying(fast));
	CHECK(TimeOf(fast) == 0.0);
	REQUIRE(fixture.Finished().size() == 1);
	CHECK(fixture.Finished()[0].Entity == fast.GetUUID());
	CHECK(fixture.Finished()[0].Clip == clip);
	CHECK(fixture.Finished()[0].Sound == 0);
	fixture.Tick(4);
	CHECK(TimeOf(source) == 9 * Tick);
	CHECK(fixture.Finished().empty());
	fixture.Tick();
	CHECK_FALSE(IsPlaying(source));
	CHECK(fixture.Finished().size() == 1);
	fixture.Tick(3);
	CHECK(fixture.Finished().empty());

	// Shorter than a tick: it plays in the tick it starts in and finishes in the next.
	Entity tiny = fixture.AddSource(fixture.AddClip("Tiny.wav", 10), "Tiny");
	fixture.Tick();
	CHECK(IsPlaying(tiny));
	fixture.Tick();
	CHECK_FALSE(IsPlaying(tiny));
	CHECK(fixture.Finished().size() == 1);
	CHECK(fixture.Scene.GetProblems().empty());
}

TEST_CASE("Audio: a loop goes back to its start point, also when it is shorter than a tick")
{
	AudioWorldFixture fixture;
	const AssetHandle clip = fixture.AddClip(
		"Loop.wav", std::vector<float>(1000, 0.5f), Json::parse(R"({"LoopStart": 200, "LoopEnd": 500})"));
	Entity source = fixture.AddSource(clip);
	source.GetComponent<AudioSourceComponent>().Loop = true;
	fixture.Tick(5); // 4 ticks of 100 frames
	CHECK(TimeOf(source) == 4 * Tick);
	fixture.Tick(); // frame 500 is frame 200
	CHECK(TimeOf(source) == doctest::Approx(200.0 / 6400.0).epsilon(1e-12));
	fixture.Tick(300);
	CHECK(TimeOf(source) == doctest::Approx(200.0 / 6400.0).epsilon(1e-9));
	CHECK(IsPlaying(source));
	CHECK(fixture.Finished().empty());

	// A loop of 10 frames goes around 10 times in a tick.
	const AssetHandle tiny =
		fixture.AddClip("TinyLoop.wav", std::vector<float>(1000, 0.5f), Json::parse(R"({"LoopEnd": 30})"));
	Entity small = fixture.AddSource(tiny, "Small");
	small.GetComponent<AudioSourceComponent>().Loop = true;
	fixture.Tick(2);
	CHECK(TimeOf(small) == doctest::Approx(10.0 / 6400.0).epsilon(1e-9));
	CHECK(IsPlaying(small));
}

TEST_CASE("Audio: stop, pause, resume and seek, with and without fades")
{
	AudioWorldFixture fixture;
	Entity source = fixture.AddSource(fixture.AddClip("Long.wav", 6400));
	fixture.Tick(5);
	AudioWorld& audio = fixture.Audio();

	audio.Pause(source);
	CHECK_FALSE(IsPlaying(source));
	fixture.Tick(3);
	CHECK(TimeOf(source) == 4 * Tick);
	audio.Resume(source);
	fixture.Tick(2);
	CHECK(TimeOf(source) == 5 * Tick);

	// A pause that fades holds the time where the fade ends.
	audio.Pause(source, static_cast<float>(4 * Tick));
	fixture.Tick(3);
	CHECK(IsPlaying(source));
	CHECK(audio.FindSourceState(source.GetUUID())->Fade.Get() == 0.25f);
	fixture.Tick();
	CHECK_FALSE(IsPlaying(source));
	CHECK(TimeOf(source) == 9 * Tick);

	audio.Resume(source, static_cast<float>(2 * Tick));
	CHECK(audio.FindSourceState(source.GetUUID())->Fade.Get() == 0.0f);
	fixture.Tick();
	CHECK(audio.FindSourceState(source.GetUUID())->Fade.Get() == 0.5f);
	fixture.Tick();

	const uint32_t serial = audio.FindSourceState(source.GetUUID())->Serial;
	audio.Seek(source, 0.5);
	CHECK(audio.FindSourceState(source.GetUUID())->Serial != serial);
	fixture.Tick();
	CHECK(TimeOf(source) == 0.5);
	fixture.Tick();
	CHECK(TimeOf(source) == 0.5 + Tick);

	audio.Stop(source, static_cast<float>(2 * Tick));
	fixture.Tick();
	CHECK(IsPlaying(source));
	fixture.Tick();
	CHECK_FALSE(IsPlaying(source));
	CHECK(TimeOf(source) == 0.0);
	CHECK(fixture.Finished().empty()); // stopped is not finished

	audio.Play(source);
	fixture.Tick(3);
	CHECK(TimeOf(source) == 2 * Tick);
	audio.Play(source);
	CHECK(TimeOf(source) == 0.0);
}

TEST_CASE("Audio: sounds without an entity end, fade, and are replaced by the next piece of music")
{
	AudioWorldFixture fixture;
	const AssetHandle shortClip = fixture.AddClip("Short.wav", 300);
	const AssetHandle songA = fixture.AddClip("A.wav", 6400);
	const AssetHandle songB = fixture.AddClip("B.wav", 6400);
	fixture.Tick();
	AudioWorld& audio = fixture.Audio();

	const Result<uint32_t> one = audio.PlayOneShot(shortClip, {});
	REQUIRE(one);
	fixture.Tick(3);
	CHECK(audio.FindSound(*one)->Time == 2 * Tick);
	fixture.Tick();
	CHECK(audio.FindSound(*one) == nullptr);
	REQUIRE(fixture.Finished().size() == 1);
	CHECK(fixture.Finished()[0].Sound == *one);
	CHECK_FALSE(fixture.Finished()[0].Entity.IsValid());

	const Result<uint32_t> first = audio.PlayMusic(songA, {});
	REQUIRE(first);
	CHECK(*audio.PlayMusic(songA, {}) == *first); // it plays already
	fixture.Tick(3);
	AudioPlayOptions crossfade;
	crossfade.Loop = true;
	crossfade.FadeIn = static_cast<float>(4 * Tick);
	const Result<uint32_t> second = audio.PlayMusic(songB, crossfade);
	REQUIRE(second);
	CHECK(*second != *first);
	fixture.Tick(3);
	CHECK(audio.FindSound(*first)->Fade.Get() == 0.25f);
	CHECK(audio.FindSound(*second)->Fade.Get() == 0.75f);
	fixture.Tick(2);
	CHECK(audio.FindSound(*first) == nullptr);
	CHECK(audio.FindSound(*second)->Bus == AudioBus::Music);
	CHECK(audio.FindSound(*second)->Loop);

	// StopAll by bus: sources and sounds.
	Entity effects = fixture.AddSource(songA, "Effects");
	const Result<uint32_t> beep = audio.PlayOneShot(songA, {});
	REQUIRE(beep);
	audio.StopAll(fixture.Scene, AudioBus::SFX);
	CHECK_FALSE(IsPlaying(effects));
	CHECK(audio.FindSound(*beep) == nullptr);
	CHECK(audio.FindSound(*second) != nullptr);
	audio.StopAll(fixture.Scene, std::nullopt);
	CHECK(audio.GetSounds().empty());

	audio.SetBusVolume(AudioBus::Music, 0.0f, static_cast<float>(4 * Tick));
	fixture.Tick();
	CHECK(audio.GetBusVolume(AudioBus::Music) == 0.75f);
	fixture.Tick(4);
	CHECK(audio.GetBusVolume(AudioBus::Music) == 0.0f);
}

TEST_CASE("Audio: only persisting sounds survive a new scene, and sources destroyed or disabled go quiet")
{
	AudioWorldFixture fixture;
	const AssetHandle clip = fixture.AddClip("Long.wav", 6400);
	Entity source = fixture.AddSource(clip);
	Entity parent = fixture.Scene.CreateEntity("Parent");
	fixture.Tick();
	AudioWorld& audio = fixture.Audio();
	AudioPlayOptions persist;
	persist.Persist = true;
	const uint32_t stays = *audio.PlayOneShot(clip, persist);
	const uint32_t goes = *audio.PlayOneShot(clip, {});
	audio.OnSceneLoad();
	CHECK(audio.FindSound(stays) != nullptr);
	CHECK(audio.FindSound(goes) == nullptr);
	CHECK(audio.FindSourceState(source.GetUUID()) == nullptr);

	fixture.Tick(3);
	CHECK(TimeOf(source) == 2 * Tick);
	REQUIRE(fixture.Scene.SetParent(source, parent));
	fixture.Tick();
	CHECK(TimeOf(source) == 3 * Tick);
	fixture.Scene.SetEnabled(parent, false);
	fixture.Tick(3);
	CHECK(TimeOf(source) == 3 * Tick);
	CHECK_FALSE(audio.FindSourceState(source.GetUUID())->Running);
	fixture.Scene.SetEnabled(parent, true);
	fixture.Tick(2);
	CHECK(TimeOf(source) == 4 * Tick);
	const UUID uuid = source.GetUUID();
	fixture.Scene.DestroyEntity(parent);
	fixture.Tick();
	CHECK(audio.FindSourceState(uuid) == nullptr);
}

TEST_CASE("Audio: a clip reloaded or removed while it plays")
{
	AudioWorldFixture fixture;
	const AssetHandle clip = fixture.AddClip("Clip.wav", 6400);
	Entity source = fixture.AddSource(clip);
	fixture.Tick();
	const uint32_t sound = *fixture.Audio().PlayOneShot(clip, {});
	fixture.Tick(10);

	// Shorter now: what was further is past its end.
	fixture.WriteClip("Clip.wav", std::vector<float>(500, 0.5f));
	REQUIRE(fixture.Assets.ReloadAsset(clip));
	fixture.Tick();
	CHECK_FALSE(IsPlaying(source));
	CHECK(fixture.Audio().FindSound(sound) == nullptr);
	CHECK(fixture.Finished().size() == 2);

	const uint32_t next = *fixture.Audio().PlayOneShot(clip, {});
	fixture.Audio().Play(source);
	fixture.Tick(2);
	ScopedLogCapture log;
	fixture.Directory.WriteFile("Assets/Clip.wav", "no longer a sound");
	CHECK_FALSE(fixture.Assets.ReloadAsset(clip));
	fixture.Tick();
	CHECK(fixture.Audio().FindSound(next) == nullptr);
	CHECK(TimeOf(source) == Tick); // it waits for its clip
	CHECK(fixture.Scene.GetProblems().size() == 1);
}

TEST_CASE("Audio: what cannot be played is a problem of the world")
{
	AudioWorldFixture fixture;
	ScopedLogCapture log;
	const AssetHandle clip = fixture.AddClip("Clip.wav", 6400);
	fixture.AddSource(UUID(12345), "Missing");
	Entity backwards = fixture.AddSource(clip, "Backwards");
	backwards.GetComponent<AudioSourceComponent>().Pitch = -1.0f;
	Entity frozen = fixture.AddSource(clip, "Frozen");
	frozen.GetComponent<AudioSourceComponent>().Pitch = 0.0f;
	Entity inside = fixture.AddSource(clip, "Inside");
	inside.GetComponent<AudioSourceComponent>().MaxDistance = 0.5f;
	fixture.AddSource(UUID(), "Silent"); // no clip yet: no problem
	fixture.Scene.CreateEntity("Ear").AddComponent<AudioListenerComponent>();
	fixture.Scene.CreateEntity("Other").AddComponent<AudioListenerComponent>();
	fixture.Tick(3);
	CHECK(fixture.Scene.GetProblems().size() == 5);
	CHECK(TimeOf(backwards) == 0.0);
	CHECK(TimeOf(frozen) == 0.0);
}

TEST_CASE("Audio: the listener is the active AudioListener, else the primary camera")
{
	AudioWorldFixture fixture;
	Entity camera = fixture.Scene.CreateEntity("Camera");
	camera.AddComponent<CameraComponent>();
	camera.AddComponent<TransformComponent>().Translation = { 1.0f, 2.0f, 3.0f };
	fixture.Tick();
	CHECK(fixture.Audio().GetListener().Position == glm::vec3(1.0f, 2.0f, 3.0f));
	camera.GetComponent<TransformComponent>().Translation.x = 2.0f;
	fixture.Tick();
	CHECK(fixture.Audio().GetListener().Velocity.x == doctest::Approx(64.0f));

	Entity ear = fixture.Scene.CreateEntity("Ear");
	ear.AddComponent<AudioListenerComponent>().Volume = 0.5f;
	TransformComponent& transform = ear.AddComponent<TransformComponent>();
	transform.Translation = { 5.0f, 0.0f, 0.0f };
	// Turned half around: its right is the world's left.
	transform.Rotation = glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0.0f, 1.0f, 0.0f));
	fixture.Tick();
	CHECK(fixture.Audio().GetListener().Position.x == 5.0f);
	CHECK(fixture.Audio().GetListener().Right.x == doctest::Approx(-1.0f));
	CHECK(fixture.Audio().GetListener().Volume == 0.5f);
	CHECK(fixture.Audio().GetListener().Velocity == glm::vec3(0.0f)); // another listener has no velocity yet
}

TEST_CASE("Audio: copies in the middle of fades and loops go on alike, and sound is part of the hash")
{
	AudioWorldFixture fixture;
	const AssetHandle clip = fixture.AddClip("Clip.wav", 1000);
	Entity source = fixture.AddSource(clip);
	source.GetComponent<AudioSourceComponent>().Loop = true;
	fixture.Tick();
	AudioPlayOptions options;
	options.Loop = true;
	options.Position = glm::vec3(1.0f);
	const uint32_t sound = *fixture.Audio().PlayOneShot(clip, options);
	fixture.Audio().SetBusVolume(AudioBus::UI, 0.5f, 1.0f);
	fixture.Audio().Stop(source, 0.5f);
	fixture.Tick(7);

	Scope<World> copy = World::Copy(fixture.Scene);
	fixture.Attach(*copy);
	CHECK(copy->ComputeStateHash() == fixture.Scene.ComputeStateHash());
	for (int i = 0; i < 40; ++i)
	{
		fixture.Tick();
		fixture.Tick(1, copy.get());
		REQUIRE(copy->ComputeStateHash() == fixture.Scene.ComputeStateHash());
	}

	// What no component shows counts.
	const uint64_t before = fixture.Scene.ComputeStateHash();
	fixture.Audio().FindSound(sound)->Position.x += 1.0f;
	CHECK(fixture.Scene.ComputeStateHash() != before);
	CHECK(copy->ComputeStateHash() == before);
}

TEST_CASE("Audio: a world without sound hashes as one without audio")
{
	TestWorld plain;
	AudioWorldFixture fixture;
	plain.Scene->Tick(TimeStep(AudioWorldFixture::Step));
	fixture.Tick();
	CHECK(plain.Scene->ComputeStateHash() == fixture.Scene.ComputeStateHash());
	fixture.Audio().SetBusVolume(AudioBus::Music, 0.5f);
	CHECK(plain.Scene->ComputeStateHash() != fixture.Scene.ComputeStateHash());
}

TEST_CASE("Audio: distance models, panning and Doppler follow their formulas")
{
	const auto gain = [](AudioDistanceModel model, float distance, float rolloff = 1.0f) {
		return ComputeDistanceGain({ model, 2.0f, 10.0f, rolloff }, distance);
	};
	CHECK(gain(AudioDistanceModel::None, 7.0f) == 1.0f);
	CHECK(gain(AudioDistanceModel::Inverse, 1.0f) == 1.0f);
	CHECK(gain(AudioDistanceModel::Inverse, 4.0f) == doctest::Approx(2.0f / 4.0f));
	CHECK(gain(AudioDistanceModel::Inverse, 4.0f, 2.0f) == doctest::Approx(2.0f / 6.0f));
	CHECK(gain(AudioDistanceModel::Inverse, 100.0f) == doctest::Approx(0.2f));
	CHECK(gain(AudioDistanceModel::Linear, 6.0f) == doctest::Approx(0.5f));
	CHECK(gain(AudioDistanceModel::Linear, 10.0f) == 0.0f);
	CHECK(gain(AudioDistanceModel::Linear, 100.0f, 0.5f) == doctest::Approx(0.5f));
	CHECK(gain(AudioDistanceModel::Exponential, 8.0f) == doctest::Approx(0.25f));
	CHECK(gain(AudioDistanceModel::Exponential, 8.0f, 2.0f) == doctest::Approx(1.0f / 16.0f));
	CHECK(gain(AudioDistanceModel::Exponential, 100.0f) == doctest::Approx(0.2f));

	const AudioListenerPose listener;
	const float middle = std::numbers::sqrt2_v<float> / 2.0f;
	CHECK(ComputePan(listener, { 5.0f, 0.0f, 0.0f }).Right == doctest::Approx(1.0f));
	CHECK(ComputePan(listener, { 5.0f, 0.0f, 0.0f }).Left == doctest::Approx(0.0f));
	CHECK(ComputePan(listener, { -5.0f, 0.0f, 0.0f }).Left == doctest::Approx(1.0f));
	CHECK(ComputePan(listener, { 0.0f, 0.0f, -5.0f }).Left == doctest::Approx(middle));
	CHECK(ComputePan(listener, { 0.0f, 0.0f, 0.0f }).Right == doctest::Approx(middle));
	const AudioPan diagonal = ComputePan(listener, { 1.0f, 0.0f, -std::numbers::sqrt3_v<float> });
	CHECK(diagonal.Right == doctest::Approx(std::sin(1.5f * std::numbers::pi_v<float> / 4.0f)));

	const glm::vec3 ahead{ 0.0f, 0.0f, -10.0f };
	CHECK(ComputeDopplerPitch(listener, ahead, { 0.0f, 0.0f, 34.3f }, 1.0f, 343.0f) == doctest::Approx(1.0f / 0.9f));
	CHECK(ComputeDopplerPitch(listener, ahead, { 0.0f, 0.0f, -34.3f }, 1.0f, 343.0f) == doctest::Approx(1.0f / 1.1f));
	CHECK(ComputeDopplerPitch(listener, ahead, { 34.3f, 0.0f, 0.0f }, 1.0f, 343.0f) == doctest::Approx(1.0f));
	CHECK(ComputeDopplerPitch(listener, ahead, { 0.0f, 0.0f, 34.3f }, 0.0f, 343.0f) == 1.0f);
	CHECK(ComputeDopplerPitch(listener, ahead, { 0.0f, 0.0f, 1.0e9f }, 1.0f, 343.0f) == 2.0f);
	AudioListenerPose moving;
	moving.Velocity = { 0.0f, 0.0f, -34.3f };
	CHECK(ComputeDopplerPitch(moving, ahead, glm::vec3(0.0f), 1.0f, 343.0f) == doctest::Approx(1.1f));
}

TEST_CASE("Audio: the project's settings set the buses and are checked")
{
	AudioSettings settings;
	settings.MusicVolume = 0.25f;
	TestWorld world;
	AudioSetup setup;
	setup.Settings = settings;
	REQUIRE(AttachAudio(*world.Scene, setup));
	CHECK(AudioWorld::Find(*world.Scene)->GetBusVolume(AudioBus::Music) == 0.25f);
	CHECK(AudioWorld::Find(*world.Scene)->GetBusVolume(AudioBus::SFX) == 1.0f);

	CHECK(ValidateAudioSettings(settings));
	for (const auto change :
	     { +[](AudioSettings& s) { s.MaxVoices = 0; }, +[](AudioSettings& s) { s.MaxVoices = MaxAudioVoices + 1; },
	       +[](AudioSettings& s) { s.SFXVolume = -1.0f; }, +[](AudioSettings& s) { s.MasterVolume = std::nanf(""); },
	       +[](AudioSettings& s) { s.DopplerFactor = -1.0f; }, +[](AudioSettings& s) { s.SpeedOfSound = 0.0f; } })
	{
		AudioSettings wrong;
		change(wrong);
		CHECK_FALSE(ValidateAudioSettings(wrong));
	}
}
