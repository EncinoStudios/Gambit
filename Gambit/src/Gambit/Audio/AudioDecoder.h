#pragma once

#include "Gambit/Core/Base.h"
#include "Gambit/Core/Result.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Gambit
{
	enum class AudioFileFormat : uint8_t
	{
		Wav,
		Flac,
		Mp3,
		Vorbis // Ogg Vorbis
	};

	// "WAV", "FLAC", "MP3", "Ogg Vorbis".
	[[nodiscard]] std::string_view ToString(AudioFileFormat format) noexcept;

	// What a sound file may hold (D-160). Anything else is refused.
	inline constexpr uint32_t MinAudioSampleRate = 4000;
	inline constexpr uint32_t MaxAudioSampleRate = 192000;
	inline constexpr uint32_t MaxAudioChannels = 2;
	inline constexpr uint64_t MaxAudioSeconds = 4ull * 60 * 60;

	struct AudioFileInfo
	{
		AudioFileFormat Format = AudioFileFormat::Wav;
		uint32_t SampleRate = 0;
		uint32_t Channels = 0;
		uint64_t FrameCount = 0; // frames of the file; a frame holds one sample per channel
	};

	// Decodes a sound file held in memory into 32 bit floating point frames. Samples that are no numbers are silence
	// and the others are within [-8, 8], whatever the file says. One thread at a time.
	class AudioDecoder
	{
	public:
		using File = Ref<const std::vector<std::byte>>;

		// Recognizes the format by the first bytes. An error says why the file is no sound that the engine plays.
		[[nodiscard]] static Result<Scope<AudioDecoder>> Open(File file);

		virtual ~AudioDecoder() = default;
		AudioDecoder(const AudioDecoder&) = delete;
		AudioDecoder& operator=(const AudioDecoder&) = delete;

		// FrameCount is what the file says; a damaged one may hold fewer.
		[[nodiscard]] const AudioFileInfo& GetInfo() const noexcept { return m_Info; }
		// Reads at most `frames` frames (interleaved) and returns how many; fewer only at the end of what can be read.
		[[nodiscard]] uint64_t Read(float* samples, uint64_t frames);
		// The next Read starts at `frame`. False when the file cannot be read there; nothing more is read then, since
		// the libraries do not promise a state to go on from (dr_flac reads outside its buffers).
		[[nodiscard]] bool Seek(uint64_t frame);

	protected:
		AudioDecoder() = default;
		[[nodiscard]] virtual uint64_t ReadFrames(float* samples, uint64_t frames) = 0;
		[[nodiscard]] virtual bool SeekFrame(uint64_t frame) = 0;

		AudioFileInfo m_Info;

	private:
		bool m_Failed = false;
	};
}
