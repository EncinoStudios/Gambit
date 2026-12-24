#include <doctest/doctest.h>

#include "Audio/AudioTestSupport.h"
#include "Automation/AutomationFixture.h"
#include "ECS/TestWorld.h"
#include "TestSupport.h"
#include "TestUtils/TempDirectory.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Audio/AudioClip.h"
#include "Gambit/Math/Random.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// The whole file, decoded through AudioDecoder alone, as the mixer's streams read it.
	std::vector<float> DecodeStreamed(const AudioData& data, uint64_t chunk)
	{
		REQUIRE(data.IsStreamed());
		Result<Scope<AudioDecoder>> decoder = AudioDecoder::Open(data.File);
		REQUIRE(decoder);
		const uint32_t channels = data.Info.Channels;
		std::vector<float> samples;
		std::vector<float> part(chunk * channels);
		for (;;)
		{
			const uint64_t read = (*decoder)->Read(part.data(), chunk);
			samples.insert(samples.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(read * channels));
			if (read < chunk)
			{
				return samples;
			}
		}
	}

	// The root mean square of the difference between a decoded lossy tone and the known one, at the best alignment
	// within `maxDelay` frames (MP3 encoders add frames at the start).
	double ToneError(
		const std::vector<float>& samples, double frequency, uint64_t maxDelay, uint32_t channel = 0,
		uint32_t channels = 1, double amplitude = 0.5)
	{
		double best = 1e9;
		for (uint64_t delay = 0; delay <= maxDelay; ++delay)
		{
			double sum = 0.0;
			constexpr uint64_t From = 500;
			constexpr uint64_t Count = 2000;
			REQUIRE((From + Count + delay) * channels <= samples.size());
			for (uint64_t i = From; i < From + Count; ++i)
			{
				const double difference =
					samples[(i + delay) * channels + channel] - ToneSample(i, frequency, amplitude);
				sum += difference * difference;
			}
			best = std::min(best, std::sqrt(sum / Count));
		}
		return best;
	}

	// Parsing and reading a damaged file may fail or succeed, but it ends, and what it gives is sound.
	void CheckHostile(const std::vector<std::byte>& file)
	{
		for (const bool streamed : { false, true })
		{
			AudioImportSettings settings;
			settings.Streaming = streamed;
			LoadReport report;
			const Result<Ref<AudioClip>> clip = AudioClip::Parse(file, settings, "hostile", report);
			if (!clip)
			{
				CHECK_FALSE(clip.GetError().Message.empty());
				continue;
			}
			const AudioData& data = *(*clip)->GetData();
			CHECK(data.Info.Channels >= 1);
			CHECK(data.Info.Channels <= MaxAudioChannels);
			CHECK(data.Info.SampleRate >= MinAudioSampleRate);
			CHECK(data.Info.FrameCount > 0);
			CHECK(data.LoopStart < data.LoopEnd);
			CHECK(data.LoopEnd <= data.Info.FrameCount);
			std::vector<float> samples = data.Samples;
			if (streamed)
			{
				Result<Scope<AudioDecoder>> decoder = AudioDecoder::Open(data.File);
				REQUIRE(decoder);
				samples.resize(4096 * data.Info.Channels);
				// A damaged stream ends; the bound only keeps a failure from running for ever.
				uint64_t total = 0;
				while (total < 1u << 22)
				{
					const uint64_t read = (*decoder)->Read(samples.data(), 4096);
					total += read;
					if (read < 4096)
					{
						break;
					}
				}
				CHECK(total < 1u << 22);
				// After a seek that fails there is nothing more to read.
				const bool sought = (*decoder)->Seek(data.Info.FrameCount / 2);
				const uint64_t after = (*decoder)->Read(samples.data(), 64);
				CHECK((sought || after == 0));
			}
			CHECK(std::ranges::all_of(samples, [](float sample) { return std::abs(sample) <= 8.0f; }));
		}
	}

	constexpr std::string_view HostileSources[] = { "Tone.wav", "Tone.flac",      "Tone.mp3",
		                                            "Tone.ogg", "ToneStereo.ogg", "Ramp.flac" };
}

TEST_CASE("Audio: WAV and FLAC decode to the known samples, decoded and streamed")
{
	for (const std::string_view name : { "Ramp.wav", "Ramp.flac" })
	{
		CAPTURE(name);
		const Ref<const AudioData> data = ParseAudio(ReadAudioAsset(name));
		CHECK(data->Info.SampleRate == RampRate);
		CHECK(data->Info.Channels == 1);
		CHECK(data->Info.FrameCount == RampFrames);
		CHECK(data->GetDuration() == doctest::Approx(0.25));
		CHECK(data->LoopStart == 0);
		CHECK(data->LoopEnd == RampFrames);
		CHECK_FALSE(data->IsStreamed());
		REQUIRE(data->Samples.size() == RampFrames);
		bool exact = true;
		for (uint64_t i = 0; i < RampFrames; ++i)
		{
			exact = exact && data->Samples[i] == RampSample(i);
		}
		CHECK(exact);

		AudioImportSettings streaming;
		streaming.Streaming = true;
		const Ref<const AudioData> streamed = ParseAudio(ReadAudioAsset(name), streaming);
		CHECK(streamed->Samples.empty());
		CHECK(streamed->Info.FrameCount == RampFrames);
		CHECK(DecodeStreamed(*streamed, 37) == data->Samples);
	}
	const Ref<const AudioData> stereo = ParseAudio(ReadAudioAsset("RampStereo.wav"));
	REQUIRE(stereo->Info.Channels == 2);
	CHECK(stereo->Samples[2 * 1500] == RampSample(1500));
	CHECK(stereo->Samples[2 * 1500 + 1] == -RampSample(1500));
}

TEST_CASE("Audio: Ogg Vorbis and MP3 decode to the known tone, decoded and streamed")
{
	const Ref<const AudioData> vorbis = ParseAudio(ReadAudioAsset("Tone.ogg"));
	CHECK(vorbis->Info.Format == AudioFileFormat::Vorbis);
	CHECK(vorbis->Info.FrameCount == ToneFrames);
	CHECK(vorbis->Info.SampleRate == ToneRate);
	CHECK(ToneError(vorbis->Samples, 440.0, 0) < 0.02);

	const Ref<const AudioData> mp3 = ParseAudio(ReadAudioAsset("Tone.mp3"));
	CHECK(mp3->Info.Format == AudioFileFormat::Mp3);
	CHECK(mp3->Info.SampleRate == ToneRate);
	// MP3 pads the start and the end of a sound.
	CHECK(mp3->Info.FrameCount >= ToneFrames);
	CHECK(mp3->Info.FrameCount <= ToneFrames + 4 * 1152);
	CHECK(ToneError(mp3->Samples, 440.0, 1400) < 0.03);

	const Ref<const AudioData> stereo = ParseAudio(ReadAudioAsset("ToneStereo.ogg"));
	REQUIRE(stereo->Info.Channels == 2);
	CHECK(ToneError(stereo->Samples, 440.0, 0, 0, 2) < 0.02);
	CHECK(ToneError(stereo->Samples, 880.0, 0, 1, 2, 0.25) < 0.02);

	AudioImportSettings streaming;
	streaming.Streaming = true;
	for (const std::string_view name : { "Tone.ogg", "Tone.mp3", "ToneStereo.ogg" })
	{
		CAPTURE(name);
		const Ref<const AudioData> decoded = ParseAudio(ReadAudioAsset(name));
		const Ref<const AudioData> streamed = ParseAudio(ReadAudioAsset(name), streaming);
		CHECK(streamed->Info.FrameCount == decoded->Info.FrameCount);
		CHECK(DecodeStreamed(*streamed, 511) == decoded->Samples);

		// A seek lands where reading through would be.
		Result<Scope<AudioDecoder>> decoder = AudioDecoder::Open(streamed->File);
		REQUIRE(decoder);
		const uint32_t channels = decoded->Info.Channels;
		std::vector<float> part(100 * channels);
		for (const uint64_t frame : { uint64_t{ 3000 }, uint64_t{ 17 }, uint64_t{ 0 } })
		{
			CAPTURE(frame);
			REQUIRE((*decoder)->Seek(frame));
			REQUIRE((*decoder)->Read(part.data(), 100) == 100);
			float largest = 0.0f;
			for (size_t i = 0; i < part.size(); ++i)
			{
				largest = std::max(largest, std::abs(part[i] - decoded->Samples[frame * channels + i]));
			}
			// MP3 decoders carry a little state from frame to frame (the bit reservoir).
			CHECK(largest < 1e-3f);
		}
	}
}

TEST_CASE("Audio: long sounds are streamed, short ones decoded, and the import settings decide otherwise")
{
	const std::vector<float> long_(RampRate * 11, 0.25f);
	CHECK(ParseAudio(MakeWav(long_, RampRate))->IsStreamed());
	const std::vector<float> short_(RampRate * 10, 0.25f);
	CHECK_FALSE(ParseAudio(MakeWav(short_, RampRate))->IsStreamed());
	AudioImportSettings settings;
	settings.Streaming = false;
	CHECK_FALSE(ParseAudio(MakeWav(long_, RampRate), settings)->IsStreamed());

	LoadReport report;
	const AudioImportSettings parsed = ParseAudioImportSettings(
		Json::parse(R"({"Streaming": true, "LoopStart": 100, "LoopEnd": 900, "Gain": 0.5})"), "a.wav", report);
	CHECK(report.IsEmpty());
	CHECK(parsed.Streaming == true);
	const Ref<const AudioData> data = ParseAudio(MakeWav(std::vector<float>(1000, 0.1f), RampRate), parsed);
	CHECK(data->LoopStart == 100);
	CHECK(data->LoopEnd == 900);
	CHECK(data->Gain == 0.5f);

	const AudioImportSettings wrong = ParseAudioImportSettings(
		Json::parse(R"({"Streaming": 1, "LoopStart": -1, "LoopEnd": 2.5, "Gain": 100, "Loop": true})"), "a.wav",
		report);
	CHECK(report.GetWarnings().size() == 5);
	CHECK_FALSE(wrong.Streaming.has_value());
	CHECK(wrong.Gain == 1.0f);

	LoadReport loops;
	AudioImportSettings outside;
	outside.LoopStart = 500;
	outside.LoopEnd = 2000;
	const Result<Ref<AudioClip>> clip =
		AudioClip::Parse(MakeWav(std::vector<float>(1000, 0.1f), RampRate), outside, "a.wav", loops);
	REQUIRE(clip);
	CHECK(loops.GetWarnings().size() == 1);
	CHECK((*clip)->GetData()->LoopStart == 0);
	CHECK((*clip)->GetData()->LoopEnd == 1000);
}

TEST_CASE("Audio: the asset manager loads clips with their import settings and reloads them")
{
	TempDirectory directory;
	TestWorld types;
	AssetManager assets(directory.GetVFSRef(), { "Assets" }, types.Registry);
	const std::vector<std::byte> first = MakeWav(std::vector<float>(800, 0.5f), RampRate);
	directory.WriteFile("Assets/Beep.wav", std::string_view(reinterpret_cast<const char*>(first.data()), first.size()));
	assets.Scan();
	const AssetHandle handle = assets.GetHandle("Assets/Beep.wav");
	REQUIRE(handle.IsValid());
	CHECK(assets.GetType(handle) == AssetType::Audio);
	REQUIRE(assets.SetImportSettings(handle, Json::parse(R"({"LoopStart": 10, "LoopEnd": 20})")));
	const Ref<AudioClip> clip = assets.GetAsset<AudioClip>(handle);
	REQUIRE(clip != nullptr);
	const Ref<const AudioData> data = clip->GetData();
	CHECK(data->Info.FrameCount == 800);
	CHECK(data->LoopStart == 10);

	const std::vector<std::byte> second = MakeWav(std::vector<float>(1600, 0.5f), RampRate);
	directory.WriteFile(
		"Assets/Beep.wav", std::string_view(reinterpret_cast<const char*>(second.data()), second.size()));
	REQUIRE(assets.ReloadAsset(handle));
	CHECK(assets.GetAsset<AudioClip>(handle)->GetData()->Info.FrameCount == 1600);
	CHECK(data->Info.FrameCount == 800); // whoever held the old sound keeps it

	ScopedLogCapture log;
	directory.WriteFile("Assets/Beep.wav", "no sound");
	const Result<Ref<Asset>> broken = assets.ReloadAsset(handle);
	REQUIRE_FALSE(broken);
	CHECK(broken.GetError().Message.find("Assets/Beep.wav") != std::string::npos);
}

TEST_CASE("Automation: asset.info describes a sound")
{
	AutomationFixture fixture;
	fixture.CreateProject();
	fixture.Succeed(
		"asset.import",
		J(R"({"source": ")" + AudioAssetPath("Ramp.wav").generic_string()
	      + R"(", "path": "Assets/Ramp.wav", "importSettings": {"LoopStart": 500}})"));
	const Json info = fixture.Succeed("asset.info", J(R"({"asset": "Assets/Ramp.wav"})"));
	CHECK(info.at("type") == "Audio");
	const Json& content = info.at("content");
	CHECK(content.at("format") == "WAV");
	CHECK(content.at("sampleRate") == 8000);
	CHECK(content.at("channels") == 1);
	CHECK(content.at("frames") == 2000);
	CHECK(content.at("duration") == 0.25);
	CHECK(content.at("loopStart") == 500);
	CHECK(content.at("loopEnd") == 2000);
	CHECK(content.at("streamed") == false);
}

TEST_CASE("Audio: files that are no sound, or claim what none has, are refused")
{
	const auto refused = [](std::vector<std::byte> file, std::string_view expected) {
		LoadReport report;
		const Result<Ref<AudioClip>> clip = AudioClip::Parse(std::move(file), {}, "x", report);
		REQUIRE_FALSE(clip);
		CAPTURE(clip.GetError().Message);
		CAPTURE(expected);
		CHECK(clip.GetError().Message.find(expected) != std::string::npos);
	};
	const auto text = [](std::string_view content) {
		std::vector<std::byte> file;
		AppendBytes(file, content);
		return file;
	};
	refused({}, "neither WAV");
	refused(text("this is a text file"), "neither WAV");
	for (const std::string_view magic : { "RIFF", "fLaC", "OggS", "ID3" })
	{
		CAPTURE(magic);
		refused(text(magic), "");
		refused(text(std::string(magic) + std::string(5000, 'x')), "");
	}

	// Offsets in the header of MakeWav: channels 22, rate 24, data size 40.
	const std::vector<std::byte> wav = MakeWav(std::vector<float>(1000, 0.25f), RampRate);
	const auto patched = [&](size_t offset, uint64_t value, int bytes) {
		std::vector<std::byte> file = wav;
		for (int i = 0; i < bytes; ++i)
		{
			file[offset + static_cast<size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFF);
		}
		return file;
	};
	refused(patched(22, 0, 2), "");
	refused(patched(22, 3, 2), "");
	refused(MakeWav(std::vector<float>(3000, 0.25f), RampRate, 3), "channels");
	refused(patched(24, 0, 4), "");
	refused(patched(24, 100, 4), "");
	refused(MakeWav(std::vector<float>(1000, 0.25f), 2000), "sample rate");
	refused(patched(24, 4'000'000'000ull, 4), "");
	refused(patched(40, 0, 4), "");

	// A data chunk that claims more than the file holds: what is there is what the clip is.
	AudioImportSettings decoded;
	decoded.Streaming = false;
	const Ref<const AudioData> truncated = ParseAudio(patched(40, 0xFFFFFF00u, 4), decoded);
	CHECK(truncated->Info.FrameCount == 1000);

	// A FLAC stream that claims 2^36 - 1 samples (the low 36 bits of bytes 18 to 25, after "fLaC" and the block
	// header).
	std::vector<std::byte> flac = ReadAudioAsset("Tone.flac");
	flac[21] |= std::byte{ 0x0F };
	for (size_t i = 22; i < 26; ++i)
	{
		flac[i] = std::byte{ 0xFF };
	}
	refused(flac, "hours");
}

TEST_CASE("Audio: truncated and damaged files of every format are refused or read to an end")
{
	ScopedLogCapture log;
	Random random(16);
	for (const std::string_view name : HostileSources)
	{
		CAPTURE(name);
		const std::vector<std::byte> original = ReadAudioAsset(name);
		for (size_t length = 0; length < original.size(); length += 1 + original.size() / 40)
		{
			CheckHostile({ original.begin(), original.begin() + static_cast<std::ptrdiff_t>(length) });
		}
		for (int round = 0; round < 80; ++round)
		{
			std::vector<std::byte> file = original;
			// Mostly in the headers, where a wrong number does the most.
			const size_t range = round % 2 == 0 ? std::min<size_t>(file.size(), 128) : file.size();
			const int changes = 1 + static_cast<int>(random.NextU32() % 8);
			for (int i = 0; i < changes; ++i)
			{
				file[random.NextU32() % range] = static_cast<std::byte>(random.NextU32() & 0xFF);
			}
			CheckHostile(file);
		}
	}
}
