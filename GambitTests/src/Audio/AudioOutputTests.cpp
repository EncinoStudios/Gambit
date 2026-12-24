#include <doctest/doctest.h>

#include "Audio/AudioWorldFixture.h"
#include "Automation/AutomationFixture.h"
#include "TestSupport.h"

#include "Gambit/Audio/AudioOutput.h"
#include "Gambit/Audio/AudioRecorder.h"
#include "Gambit/Core/FileSystem.h"

#include <thread>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// Updates until `condition` holds, at most two seconds.
	template<typename Condition>
	bool Wait(AudioOutput& output, World& world, Condition condition)
	{
		for (int i = 0; i < 400; ++i)
		{
			output.Update(world, false);
			if (condition())
			{
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return false;
	}

	Scope<AudioOutput> MakeOutput(AudioBackend backend)
	{
		AudioOutputSettings settings;
		settings.Backend = backend;
		settings.Retry = std::chrono::milliseconds(10);
		Result<Scope<AudioOutput>> output = AudioOutput::Create(settings);
		REQUIRE(output);
		return std::move(*output);
	}
}

TEST_CASE("Audio: a device that is lost is found again, and the game goes on meanwhile")
{
	AudioWorldFixture fixture;
	ScopedLogCapture log;
	Entity source = fixture.AddSource(fixture.AddClip("Clip.wav", 6400));
	source.GetComponent<AudioSourceComponent>().Loop = true;
	const Scope<AudioOutput> output = MakeOutput(AudioBackend::Null);
	REQUIRE(output->HasDevice());
	fixture.Tick();
	output->Update(fixture.Scene, false);
	CHECK(output->GetMixer()->GetStats().Voices == 1);

	output->SetDeviceAvailable(false);
	CHECK(Wait(*output, fixture.Scene, [&] { return !output->HasDevice(); }));
	for (int i = 0; i < 10; ++i)
	{
		fixture.Tick();
		output->Update(fixture.Scene, false);
		std::this_thread::sleep_for(std::chrono::milliseconds(3));
	}
	CHECK_FALSE(output->HasDevice());

	output->SetDeviceAvailable(true);
	CHECK(Wait(*output, fixture.Scene, [&] { return output->HasDevice(); }));
	CHECK(output->GetMixer()->GetStats().Voices == 1);
}

TEST_CASE("Audio: the simulation is the same with a device, without one and without sound")
{
	AudioWorldFixture fixture;
	ScopedLogCapture log;
	const AssetHandle clip = fixture.AddClip("Clip.wav", 1000);
	const AssetHandle streamed = fixture.AddClip("Long.wav", std::vector<float>(3000, 0.1f), { { "Streaming", true } });
	fixture.AddSource(clip);
	fixture.AddSource(streamed, "Streamed").GetComponent<AudioSourceComponent>().Loop = true;
	const auto run = [&](std::optional<AudioBackend> backend, bool available = true) {
		const Scope<World> world = World::Copy(fixture.Scene);
		fixture.Attach(*world);
		Scope<AudioOutput> output;
		if (backend)
		{
			output = MakeOutput(*backend);
			output->SetPlayerVolume(AudioBus::Music, 0.3f);
			output->SetDeviceAvailable(available);
		}
		std::vector<uint64_t> hashes;
		for (int tick = 0; tick < 30; ++tick)
		{
			fixture.Tick(1, world.get());
			if (output != nullptr)
			{
				output->Update(*world, tick % 10 == 9);
			}
			hashes.push_back(world->ComputeStateHash());
		}
		return hashes;
	};
	const std::vector<uint64_t> alone = run(std::nullopt);
	CHECK(run(AudioBackend::Null) == alone);
	CHECK(run(AudioBackend::Null, false) == alone);
	CHECK(run(AudioBackend::None) == alone);
	CHECK(MakeOutput(AudioBackend::None)->GetMixer() == nullptr);
	CHECK_FALSE(MakeOutput(AudioBackend::None)->HasDevice());
}

TEST_CASE("Audio: sim.run writes what the scene sounds like and reports its levels")
{
	AutomationFixture fixture;
	ScopedLogCapture log;
	fixture.CreateProject();
	const std::vector<std::byte> tone = ReadAudioAsset("Tone.wav");
	REQUIRE(FileSystem::WriteBinary(
		fixture.GetProjectDirectory() / "Assets" / "Tone.wav", std::span<const std::byte>(tone)));
	fixture.Context.GetProject()->GetAssets().Scan();
	const Json asset = fixture.Succeed("asset.info", J(R"({"asset": "Assets/Tone.wav"})"));
	fixture.Succeed(
		"entity.create",
		J(R"({"name": "Speaker", "components": {"AudioSource": {"Clip": ")" + asset.at("handle").get<std::string>()
	      + R"(", "Spatial": false}}})"));

	const Json result = fixture.Succeed("sim.run", J(R"({"ticks": 90, "audio": "Captures/Run.wav"})"));
	const Json& audio = result.at("audio");
	CHECK(audio.at("path") == "Captures/Run.wav");
	CHECK(audio.at("sampleRate") == 48000);
	CHECK(audio.at("frames") == 72000);
	CHECK(audio.at("voicesStarted") == 1);
	CHECK(audio.at("clipped") == 0);
	CHECK(audio.at("peak").get<double>() == doctest::Approx(0.5).epsilon(0.02));
	// The clip is half a second long: the first second holds half a second of it, the second none.
	CHECK(audio.at("seconds").size() == 2);
	CHECK(audio.at("seconds")[0].at("loudness").get<double>() == doctest::Approx(-12.04).epsilon(0.02));
	CHECK(audio.at("seconds")[1].at("loudness").get<double>() == -120.0);
	const std::filesystem::path file = fixture.GetProjectDirectory() / "Captures" / "Run.wav";
	const std::string first = ReadTextFile(file);
	CHECK(first.size() == 44 + 72000 * 4);

	fixture.Reject("sim.run", J(R"({"ticks": 90, "audio": "Captures/Run.wav"})"), CommandErrorCode::AlreadyExists);
	fixture.Succeed("sim.run", J(R"({"ticks": 90, "audio": "Captures/Run.wav", "overwrite": true})"));
	CHECK(ReadTextFile(file) == first); // the same every run
	for (const char* path : { "../Out.wav", "/tmp/Out.wav", "Out.ogg" })
	{
		fixture.Reject(
			"sim.run", J(R"({"ticks": 1, "audio": ")" + std::string(path) + R"("})"),
			CommandErrorCode::InvalidArguments);
	}
	fixture.Reject("sim.run", J(R"({"ticks": 40000, "audio": "Long.wav"})"), CommandErrorCode::InvalidArguments);
	fixture.Context.SetDryRun(true);
	fixture.Reject("sim.run", J(R"({"ticks": 1, "audio": "Dry.wav"})"), CommandErrorCode::Unsupported);
}
