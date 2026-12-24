#include "gbpch.h"

#include "Gambit/Audio/AudioDecoder.h"

#include <miniaudio.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>

namespace Gambit
{
	namespace
	{
		constexpr float MaxSample = 8.0f;
		// The frames that one call of a decoder library reads: their counts are 32 bits or less.
		constexpr uint64_t ChunkFrames = 4096;

		bool StartsWith(const std::vector<std::byte>& file, std::string_view magic)
		{
			return file.size() >= magic.size() && std::memcmp(file.data(), magic.data(), magic.size()) == 0;
		}

		std::optional<AudioFileFormat> DetectFormat(const std::vector<std::byte>& file)
		{
			if (StartsWith(file, "RIFF") || StartsWith(file, "RIFX") || StartsWith(file, "RF64"))
			{
				return AudioFileFormat::Wav;
			}
			if (StartsWith(file, "fLaC"))
			{
				return AudioFileFormat::Flac;
			}
			if (StartsWith(file, "OggS"))
			{
				return AudioFileFormat::Vorbis;
			}
			// An ID3v2 tag, or the sync word of an MPEG audio frame.
			if (StartsWith(file, "ID3")
			    || (file.size() >= 2 && file[0] == std::byte{ 0xFF }
			        && (file[1] & std::byte{ 0xE0 }) == std::byte{ 0xE0 }))
			{
				return AudioFileFormat::Mp3;
			}
			return std::nullopt;
		}

		// WAV, FLAC and MP3, through miniaudio's decoders.
		class MiniaudioDecoder final : public AudioDecoder
		{
		public:
			MiniaudioDecoder() = default;
			~MiniaudioDecoder() override
			{
				if (m_Open)
				{
					ma_decoder_uninit(&m_Decoder);
				}
			}

			Result<void> Init(File file, AudioFileFormat format)
			{
				m_File = std::move(file);
				ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
				config.encodingFormat = format == AudioFileFormat::Wav ? ma_encoding_format_wav
					: format == AudioFileFormat::Flac                  ? ma_encoding_format_flac
																	   : ma_encoding_format_mp3;
				if (const ma_result result =
				        ma_decoder_init_memory(m_File->data(), m_File->size(), &config, &m_Decoder);
				    result != MA_SUCCESS)
				{
					return Error(std::format(
						"not a {} file that can be read ({})", ToString(format), ma_result_description(result)));
				}
				m_Open = true;
				ma_format sampleFormat = ma_format_unknown;
				m_Info.Format = format;
				if (ma_decoder_get_data_format(
						&m_Decoder, &sampleFormat, &m_Info.Channels, &m_Info.SampleRate, nullptr, 0)
				    != MA_SUCCESS)
				{
					return Error("the file does not say what it holds");
				}
				ma_uint64 frames = 0;
				// Unknown (0) for some FLAC streams.
				if (ma_decoder_get_length_in_pcm_frames(&m_Decoder, &frames) == MA_SUCCESS)
				{
					m_Info.FrameCount = frames;
				}
				return {};
			}

		protected:
			bool SeekFrame(uint64_t frame) override
			{
				return ma_decoder_seek_to_pcm_frame(&m_Decoder, frame) == MA_SUCCESS;
			}

			uint64_t ReadFrames(float* samples, uint64_t frames) override
			{
				ma_uint64 read = 0;
				const ma_result result = ma_decoder_read_pcm_frames(&m_Decoder, samples, frames, &read);
				return result == MA_SUCCESS || result == MA_AT_END ? read : 0;
			}

		private:
			File m_File; // the decoder reads from it
			ma_decoder m_Decoder{};
			bool m_Open = false;
		};

		// Ogg Vorbis, through Xiph's libvorbisfile (D-160).
		class VorbisDecoder final : public AudioDecoder
		{
		public:
			VorbisDecoder() = default;
			~VorbisDecoder() override
			{
				if (m_Open)
				{
					ov_clear(&m_Stream);
				}
			}

			Result<void> Init(File file)
			{
				m_File = std::move(file);
				const ov_callbacks callbacks{ ReadCallback, SeekCallback, nullptr, TellCallback };
				if (const int result = ov_open_callbacks(this, &m_Stream, nullptr, 0, callbacks); result != 0)
				{
					return Error(std::format("not an Ogg Vorbis file that can be read (libvorbis error {})", result));
				}
				m_Open = true;
				if (ov_streams(&m_Stream) != 1)
				{
					return Error("chained Ogg streams are not supported: export the sound as one stream");
				}
				const vorbis_info* info = ov_info(&m_Stream, -1);
				const ogg_int64_t frames = ov_pcm_total(&m_Stream, -1);
				if (info == nullptr || frames < 0 || info->rate < 0 || info->channels < 0)
				{
					return Error("the file does not say what it holds");
				}
				m_Info = { AudioFileFormat::Vorbis, static_cast<uint32_t>(std::min<long>(info->rate, INT32_MAX)),
					       static_cast<uint32_t>(info->channels), static_cast<uint64_t>(frames) };
				return {};
			}

		protected:
			bool SeekFrame(uint64_t frame) override
			{
				return ov_pcm_seek(&m_Stream, static_cast<ogg_int64_t>(frame)) == 0;
			}

			uint64_t ReadFrames(float* samples, uint64_t frames) override
			{
				// Damaged pages are skipped, but not without end.
				constexpr int MaxErrors = 64;
				int errors = 0;
				for (;;)
				{
					float** planes = nullptr;
					int section = 0;
					const long read =
						ov_read_float(&m_Stream, &planes, static_cast<int>(std::min(frames, ChunkFrames)), &section);
					if (read > 0)
					{
						for (long frame = 0; frame < read; ++frame)
						{
							for (uint32_t channel = 0; channel < m_Info.Channels; ++channel)
							{
								*samples++ = planes[channel][frame];
							}
						}
						return static_cast<uint64_t>(read);
					}
					if (read == 0 || ++errors > MaxErrors)
					{
						return 0;
					}
				}
			}

		private:
			static size_t ReadCallback(void* target, size_t size, size_t count, void* source)
			{
				auto& self = *static_cast<VorbisDecoder*>(source);
				if (size == 0)
				{
					return 0;
				}
				const size_t items = std::min(count, (self.m_File->size() - self.m_Position) / size);
				if (items > 0)
				{
					std::memcpy(target, self.m_File->data() + self.m_Position, items * size);
					self.m_Position += items * size;
				}
				return items;
			}

			static int SeekCallback(void* source, ogg_int64_t offset, int origin)
			{
				auto& self = *static_cast<VorbisDecoder*>(source);
				const auto size = static_cast<ogg_int64_t>(self.m_File->size());
				const ogg_int64_t base = origin == SEEK_SET ? 0
					: origin == SEEK_CUR                    ? static_cast<ogg_int64_t>(self.m_Position)
															: size;
				if (offset < -base || offset > size - base)
				{
					return -1;
				}
				self.m_Position = static_cast<size_t>(base + offset);
				return 0;
			}

			static long TellCallback(void* source)
			{
				return static_cast<long>(static_cast<VorbisDecoder*>(source)->m_Position);
			}

			File m_File;
			size_t m_Position = 0;
			OggVorbis_File m_Stream{};
			bool m_Open = false;
		};
	}

	std::string_view ToString(AudioFileFormat format) noexcept
	{
		switch (format)
		{
			case AudioFileFormat::Wav:
				return "WAV";
			case AudioFileFormat::Flac:
				return "FLAC";
			case AudioFileFormat::Mp3:
				return "MP3";
			case AudioFileFormat::Vorbis:
				return "Ogg Vorbis";
		}
		return "unknown";
	}

	Result<Scope<AudioDecoder>> AudioDecoder::Open(File file)
	{
		GB_CORE_ASSERT(file != nullptr, "AudioDecoder::Open needs a file");
		// TellCallback of libvorbisfile answers with a long, which has 32 bits on Windows.
		if (file->size() > INT32_MAX)
		{
			return Error("the file is larger than 2 GiB");
		}
		const std::optional<AudioFileFormat> format = DetectFormat(*file);
		if (!format)
		{
			return Error("neither WAV, FLAC, MP3 nor Ogg Vorbis");
		}
		Scope<AudioDecoder> decoder;
		if (*format == AudioFileFormat::Vorbis)
		{
			auto vorbis = CreateScope<VorbisDecoder>();
			if (Result<void> opened = vorbis->Init(std::move(file)); !opened)
			{
				return opened.GetError();
			}
			decoder = std::move(vorbis);
		}
		else
		{
			auto other = CreateScope<MiniaudioDecoder>();
			if (Result<void> opened = other->Init(std::move(file), *format); !opened)
			{
				return opened.GetError();
			}
			decoder = std::move(other);
		}

		const AudioFileInfo& info = decoder->GetInfo();
		if (info.Channels < 1 || info.Channels > MaxAudioChannels)
		{
			return Error(std::format("{} channels: sounds have 1 or 2", info.Channels));
		}
		if (info.SampleRate < MinAudioSampleRate || info.SampleRate > MaxAudioSampleRate)
		{
			return Error(std::format(
				"a sample rate of {} Hz: it must be between {} and {}", info.SampleRate, MinAudioSampleRate,
				MaxAudioSampleRate));
		}
		if (info.FrameCount > MaxAudioSeconds * info.SampleRate)
		{
			return Error(std::format("longer than {} hours", MaxAudioSeconds / 3600));
		}
		return decoder;
	}

	bool AudioDecoder::Seek(uint64_t frame)
	{
		m_Failed = m_Failed || !SeekFrame(frame);
		return !m_Failed;
	}

	uint64_t AudioDecoder::Read(float* samples, uint64_t frames)
	{
		uint64_t done = 0;
		while (done < frames && !m_Failed)
		{
			const uint64_t read = ReadFrames(samples + done * m_Info.Channels, std::min(frames - done, ChunkFrames));
			if (read == 0)
			{
				break;
			}
			done += read;
		}
		for (uint64_t i = 0; i < done * m_Info.Channels; ++i)
		{
			samples[i] = std::isfinite(samples[i]) ? std::clamp(samples[i], -MaxSample, MaxSample) : 0.0f;
		}
		return done;
	}
}
