#pragma once

#include "Gambit/Asset/Asset.h"
#include "Gambit/Asset/IAssetImporter.h"
#include "Gambit/Audio/AudioDecoder.h"
#include "Gambit/Serialization/Json.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Gambit
{
	class AssetManager;

	// Sounds longer than this are decoded while they play instead of when they are loaded (D-160).
	inline constexpr uint64_t StreamAudioSeconds = 10;

	// The import settings of a sound file, in its .meta file.
	struct AudioImportSettings
	{
		std::optional<bool> Streaming; // none: streamed when longer than StreamAudioSeconds
		uint64_t LoopStart = 0;        // the frame of the file a loop goes back to
		uint64_t LoopEnd = 0;          // the frame after the last one of a loop; 0: the end of the file
		float Gain = 1.0f;             // linear, 0..MaxAudioGain
	};

	inline constexpr float MaxAudioGain = 16.0f;

	// Reads "Streaming", "LoopStart", "LoopEnd" and "Gain"; what is wrong or unknown is warned about and left at its
	// default.
	[[nodiscard]] AudioImportSettings
	ParseAudioImportSettings(const Json& settings, std::string_view path, LoadReport& report);

	// The sound of a clip, never changed once made: the mixer and its threads keep it alive while they read it.
	struct AudioData
	{
		AudioFileInfo Info;
		uint64_t LoopStart = 0;
		uint64_t LoopEnd = 0; // LoopStart < LoopEnd <= Info.FrameCount
		float Gain = 1.0f;
		std::vector<float> Samples; // interleaved; empty when streamed
		AudioDecoder::File File;    // what is decoded while playing; null unless streamed

		[[nodiscard]] bool IsStreamed() const noexcept { return File != nullptr; }
		// Seconds.
		[[nodiscard]] double GetDuration() const noexcept
		{
			return static_cast<double>(Info.FrameCount) / Info.SampleRate;
		}
		[[nodiscard]] double GetLoopStartSeconds() const noexcept
		{
			return static_cast<double>(LoopStart) / Info.SampleRate;
		}
		[[nodiscard]] double GetLoopEndSeconds() const noexcept
		{
			return static_cast<double>(LoopEnd) / Info.SampleRate;
		}
	};

	// A sound (WAV, FLAC, MP3 or Ogg Vorbis, D-160).
	class AudioClip final : public Asset
	{
	public:
		static constexpr AssetType StaticType = AssetType::Audio;

		// The clip of a sound file. Loop points that do not fit the sound are warned about and dropped. An error says
		// why the file is refused.
		[[nodiscard]] static Result<Ref<AudioClip>> Parse(
			std::vector<std::byte> file, const AudioImportSettings& settings, std::string_view path,
			LoadReport& report);

		[[nodiscard]] AssetType GetType() const noexcept override { return StaticType; }
		// Never null.
		[[nodiscard]] const Ref<const AudioData>& GetData() const noexcept { return m_Data; }

		explicit AudioClip(Ref<const AudioData> data)
			: m_Data(std::move(data))
		{}

	private:
		Ref<const AudioData> m_Data;
	};

	// Loads AudioClip assets.
	class AudioImporter final : public IAssetImporter
	{
	public:
		[[nodiscard]] AssetType GetType() const noexcept override { return AssetType::Audio; }
		[[nodiscard]] Result<Ref<Asset>> Load(const AssetLoadContext& context) const override;
	};

	// The importer of the audio module (see RegisterEngineAssets).
	void RegisterAudioAssets(AssetManager& manager);
}
