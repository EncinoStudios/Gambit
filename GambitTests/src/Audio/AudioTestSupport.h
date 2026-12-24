#pragma once

#include "Gambit/Audio/AudioClip.h"
#include "Gambit/Core/FileSystem.h"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <string_view>
#include <vector>

// The known signals of GambitTests/Assets/Audio (tools/gen_test_audio.py) and sound files made in memory.
namespace Gambit::Tests
{
	inline constexpr uint32_t RampRate = 8000;
	inline constexpr uint64_t RampFrames = 2000;
	inline constexpr uint32_t ToneRate = 8000;
	inline constexpr uint64_t ToneFrames = 4000;
	inline constexpr uint64_t ClickFrames = 1000;

	// Frame `frame` of Ramp.wav: every frame says where it is.
	[[nodiscard]] inline float RampSample(uint64_t frame)
	{
		return static_cast<float>((static_cast<int64_t>(frame) - static_cast<int64_t>(RampFrames / 2)) * 16) / 32768.0f;
	}

	[[nodiscard]] inline float ToneSample(uint64_t frame, double frequency = 440.0, double amplitude = 0.5)
	{
		return static_cast<float>(
			amplitude * std::sin(2.0 * std::numbers::pi * frequency * static_cast<double>(frame) / ToneRate));
	}

	[[nodiscard]] inline std::filesystem::path AudioAssetPath(std::string_view name)
	{
		return std::filesystem::path(GB_TEST_ASSETS_DIR) / "Audio" / name;
	}

	[[nodiscard]] inline std::vector<std::byte> ReadAudioAsset(std::string_view name)
	{
		Result<Buffer> bytes = FileSystem::ReadBinary(AudioAssetPath(name));
		REQUIRE_MESSAGE(bytes, name);
		const auto* begin = static_cast<const std::byte*>(bytes->Data());
		return std::vector<std::byte>(begin, begin + bytes->Size());
	}

	inline void AppendBytes(std::vector<std::byte>& file, std::string_view text)
	{
		for (const char c : text)
		{
			file.push_back(static_cast<std::byte>(c));
		}
	}

	inline void AppendLittleEndian(std::vector<std::byte>& file, uint64_t value, int bytes)
	{
		for (int i = 0; i < bytes; ++i)
		{
			file.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFF));
		}
	}

	// A 16 bit PCM WAV file of interleaved samples in -1..1.
	[[nodiscard]] inline std::vector<std::byte>
	MakeWav(const std::vector<float>& samples, uint32_t rate, uint32_t channels = 1)
	{
		std::vector<std::byte> file;
		AppendBytes(file, "RIFF");
		AppendLittleEndian(file, 36 + samples.size() * 2, 4);
		AppendBytes(file, "WAVEfmt ");
		AppendLittleEndian(file, 16, 4);
		AppendLittleEndian(file, 1, 2);
		AppendLittleEndian(file, channels, 2);
		AppendLittleEndian(file, rate, 4);
		AppendLittleEndian(file, static_cast<uint64_t>(rate) * channels * 2, 4);
		AppendLittleEndian(file, channels * 2ull, 2);
		AppendLittleEndian(file, 16, 2);
		AppendBytes(file, "data");
		AppendLittleEndian(file, samples.size() * 2, 4);
		for (const float sample : samples)
		{
			const auto value = static_cast<int16_t>(std::lround(std::fmin(std::fmax(sample, -1.0f), 1.0f) * 32767.0f));
			AppendLittleEndian(file, static_cast<uint16_t>(value), 2);
		}
		return file;
	}

	[[nodiscard]] inline Ref<const AudioData>
	ParseAudio(std::vector<std::byte> file, const AudioImportSettings& settings = {})
	{
		LoadReport report;
		Result<Ref<AudioClip>> clip = AudioClip::Parse(std::move(file), settings, "test", report);
		REQUIRE_MESSAGE(clip, clip.GetError().Message);
		return (*clip)->GetData();
	}
}
