#pragma once

#include "Gambit/Audio/AudioClip.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace Gambit
{
	// The frame of the file that the `frame`-th frame of a playback is: past LoopEnd a loop goes around.
	[[nodiscard]] uint64_t GetAudioClipFrame(const AudioData& clip, uint64_t frame, bool loop) noexcept;

	// Decodes a streamed clip ahead of the voice that plays it: a ring of the frames of one playback, filled by one
	// thread (Fill) and read by one other (Read, Discard) without locks. Frames are counted as they are played, so a
	// loop is already unrolled in the ring.
	class AudioStream
	{
	public:
		static constexpr uint64_t Capacity = 1u << 15; // frames; 0.68 s at 48 kHz

		// Plays from `frame` of the clip, which must be streamed.
		AudioStream(Ref<const AudioData> clip, uint64_t frame, bool loop);

		// Decodes until the ring is full or the sound is over.
		void Fill();

		// The `frame`-th frame of the clip as played (two channels; mono twice). False when it is not decoded yet.
		[[nodiscard]] bool Read(uint64_t frame, float* sample) const noexcept;
		// Frames before `frame` are not read again.
		void Discard(uint64_t frame) noexcept { m_Consumed.store(frame, std::memory_order_release); }
		// Nothing more will be decoded than what Read finds.
		[[nodiscard]] bool IsComplete() const noexcept { return m_Complete.load(std::memory_order_acquire); }

	private:
		Ref<const AudioData> m_Clip;
		bool m_Loop = false;
		Scope<AudioDecoder> m_Decoder;
		std::vector<float> m_Ring;
		uint64_t m_First = 0;            // of the playback
		std::atomic<uint64_t> m_Written; // the frame after the last one decoded
		std::atomic<uint64_t> m_Consumed;
		std::atomic<bool> m_Complete{ false };
		uint64_t m_Position = 0; // of the decoder, in the file
	};
}
