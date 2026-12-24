#include "gbpch.h"

#include "Gambit/Audio/AudioClip.h"

#include "Gambit/Asset/AssetManager.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Gambit
{
	namespace
	{
		// What a decoded sound may take: enough for any real clip, and in proportion to a large file (as D-131).
		constexpr uint64_t DecodedBudget = 256ull * 1024 * 1024;
		constexpr uint64_t DecodedBudgetPerFileByte = 64;
		constexpr uint64_t ChunkFrames = 4096;

		// Decodes from the current place to the end, at most `maxFrames`. Returns false when there is more.
		bool DecodeAll(AudioDecoder& decoder, uint64_t maxFrames, std::vector<float>& samples)
		{
			constexpr uint64_t Step = 16 * 1024;
			const uint32_t channels = decoder.GetInfo().Channels;
			uint64_t frames = 0;
			for (;;)
			{
				const uint64_t wanted = std::min(Step, maxFrames + 1 - frames);
				samples.resize((frames + wanted) * channels);
				const uint64_t read = decoder.Read(samples.data() + frames * channels, wanted);
				frames += read;
				if (frames > maxFrames)
				{
					return false;
				}
				if (read < wanted)
				{
					samples.resize(frames * channels);
					samples.shrink_to_fit();
					return true;
				}
			}
		}

		// The frames of a file that does not say how many it holds.
		uint64_t CountFrames(AudioDecoder& decoder, uint64_t maxFrames)
		{
			std::vector<float> samples(ChunkFrames * MaxAudioChannels);
			uint64_t frames = 0;
			while (frames <= maxFrames)
			{
				const uint64_t read = decoder.Read(samples.data(), ChunkFrames);
				if (read == 0)
				{
					break;
				}
				frames += read;
			}
			return frames;
		}
	}

	AudioImportSettings ParseAudioImportSettings(const Json& settings, std::string_view path, LoadReport& report)
	{
		AudioImportSettings result;
		if (!settings.is_object())
		{
			return result;
		}
		const auto frame = [&](const std::string& key, const Json& value, uint64_t& target) {
			if (value.is_number_unsigned())
			{
				target = value.get<uint64_t>();
			}
			else
			{
				report.Warn(path, std::format("import setting {} must be a frame number (0 or above)", key));
			}
		};
		for (const auto& [key, value] : settings.items())
		{
			if (key == "Streaming" && value.is_boolean())
			{
				result.Streaming = value.get<bool>();
			}
			else if (key == "Streaming")
			{
				report.Warn(path, "import setting Streaming must be true or false");
			}
			else if (key == "LoopStart")
			{
				frame(key, value, result.LoopStart);
			}
			else if (key == "LoopEnd")
			{
				frame(key, value, result.LoopEnd);
			}
			else if (key == "Gain")
			{
				const double gain = value.is_number() ? value.get<double>() : -1.0;
				if (gain >= 0.0 && gain <= MaxAudioGain)
				{
					result.Gain = static_cast<float>(gain);
				}
				else
				{
					report.Warn(path, std::format("import setting Gain must be a number from 0 to {}", MaxAudioGain));
				}
			}
			else
			{
				report.Warn(path, std::format("unknown import setting '{}'", key));
			}
		}
		return result;
	}

	Result<Ref<AudioClip>> AudioClip::Parse(
		std::vector<std::byte> file, const AudioImportSettings& settings, std::string_view path, LoadReport& report)
	{
		const uint64_t fileSize = file.size();
		const AudioDecoder::File shared = CreateRef<const std::vector<std::byte>>(std::move(file));
		Result<Scope<AudioDecoder>> opened = AudioDecoder::Open(shared);
		if (!opened)
		{
			return opened.GetError();
		}
		AudioDecoder& decoder = **opened;

		auto data = CreateRef<AudioData>();
		data->Info = decoder.GetInfo();
		data->Gain = settings.Gain;
		const uint64_t maxFrames = MaxAudioSeconds * data->Info.SampleRate;
		if (data->Info.FrameCount == 0)
		{
			data->Info.FrameCount = CountFrames(decoder, maxFrames);
			if (data->Info.FrameCount > maxFrames || !decoder.Seek(0))
			{
				return Error("the file does not say how long it is, and it cannot be counted");
			}
		}
		const bool streamed =
			settings.Streaming.value_or(data->Info.FrameCount > StreamAudioSeconds * data->Info.SampleRate);
		if (streamed)
		{
			// That the stream can be read at all is better found here than while playing.
			float first[MaxAudioChannels] = {};
			if (data->Info.FrameCount == 0 || decoder.Read(first, 1) != 1)
			{
				return Error("the file holds no sound");
			}
			data->File = shared;
		}
		else
		{
			const uint64_t budget = DecodedBudget + DecodedBudgetPerFileByte * fileSize;
			const uint64_t budgetFrames = budget / (sizeof(float) * data->Info.Channels);
			if (!DecodeAll(decoder, std::min(maxFrames, budgetFrames), data->Samples))
			{
				return Error(
					std::format("decoded it takes more than {} MiB: import it with Streaming", budget / (1024 * 1024)));
			}
			// What is there, whatever the header says.
			data->Info.FrameCount = data->Samples.size() / data->Info.Channels;
			if (data->Info.FrameCount == 0)
			{
				return Error("the file holds no sound");
			}
		}

		data->LoopStart = settings.LoopStart;
		data->LoopEnd = settings.LoopEnd == 0 ? data->Info.FrameCount : settings.LoopEnd;
		if (data->LoopEnd > data->Info.FrameCount || data->LoopStart >= data->LoopEnd)
		{
			report.Warn(
				path,
				std::format(
					"the loop from frame {} to {} does not fit the {} frames of the sound: it loops as a whole",
					settings.LoopStart, settings.LoopEnd, data->Info.FrameCount));
			data->LoopStart = 0;
			data->LoopEnd = data->Info.FrameCount;
		}
		return CreateRef<AudioClip>(Ref<const AudioData>(std::move(data)));
	}

	Result<Ref<Asset>> AudioImporter::Load(const AssetLoadContext& context) const
	{
		Result<Buffer> bytes = context.Vfs.ReadBinary(context.Record.Path);
		if (!bytes)
		{
			return AddSource(context.Record.Path, bytes.GetError());
		}
		const auto* begin = static_cast<const std::byte*>(bytes->Data());
		const AudioImportSettings settings =
			ParseAudioImportSettings(context.Metadata.ImportSettings, context.Record.Path, context.Report);
		Result<Ref<AudioClip>> clip = AudioClip::Parse(
			std::vector<std::byte>(begin, begin + bytes->Size()), settings, context.Record.Path, context.Report);
		if (!clip)
		{
			return AddSource(context.Record.Path, clip.GetError());
		}
		return Ref<Asset>(std::move(*clip));
	}

	void RegisterAudioAssets(AssetManager& manager)
	{
		manager.RegisterImporter(CreateScope<AudioImporter>());
	}
}
