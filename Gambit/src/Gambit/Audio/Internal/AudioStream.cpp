#include "gbpch.h"

#include "Gambit/Audio/Internal/AudioStream.h"

#include <algorithm>

namespace Gambit
{
	uint64_t GetAudioClipFrame(const AudioData& clip, uint64_t frame, bool loop) noexcept
	{
		if (!loop || frame < clip.LoopEnd)
		{
			return frame;
		}
		return clip.LoopStart + (frame - clip.LoopStart) % (clip.LoopEnd - clip.LoopStart);
	}

	AudioStream::AudioStream(Ref<const AudioData> clip, uint64_t frame, bool loop)
		: m_Clip(std::move(clip)),
		  m_Loop(loop),
		  m_Ring(Capacity * m_Clip->Info.Channels),
		  m_First(frame),
		  m_Written(frame),
		  m_Consumed(frame),
		  m_Position(GetAudioClipFrame(*m_Clip, frame, loop))
	{
		Result<Scope<AudioDecoder>> decoder = AudioDecoder::Open(m_Clip->File);
		if (!decoder || !(*decoder)->Seek(m_Position))
		{
			GB_CORE_WARN("audio: a stream cannot be read at frame {}", m_Position);
			m_Complete.store(true, std::memory_order_release);
			return;
		}
		m_Decoder = std::move(*decoder);
	}

	void AudioStream::Fill()
	{
		if (m_Complete.load(std::memory_order_relaxed))
		{
			return;
		}
		const uint64_t channels = m_Clip->Info.Channels;
		const uint64_t end = m_Loop ? m_Clip->LoopEnd : m_Clip->Info.FrameCount;
		uint64_t written = m_Written.load(std::memory_order_relaxed);
		bool restarted = false;
		while (true)
		{
			const uint64_t consumed = std::max(m_Consumed.load(std::memory_order_acquire), m_First);
			const uint64_t used = written > consumed ? written - consumed : 0;
			if (used >= Capacity)
			{
				break;
			}
			if (m_Position >= end)
			{
				if (!m_Loop || !m_Decoder->Seek(m_Clip->LoopStart))
				{
					m_Complete.store(true, std::memory_order_release);
					break;
				}
				m_Position = m_Clip->LoopStart;
			}
			const uint64_t offset = written % Capacity;
			const uint64_t frames = std::min({ Capacity - used, Capacity - offset, end - m_Position });
			const uint64_t read = m_Decoder->Read(m_Ring.data() + offset * channels, frames);
			written += read;
			m_Position += read;
			m_Written.store(written, std::memory_order_release);
			if (read < frames)
			{
				// The file holds less than it says. A loop goes on from its start, unless nothing is there.
				if (!m_Loop || (restarted && read == 0))
				{
					m_Complete.store(true, std::memory_order_release);
					break;
				}
				restarted = read == 0;
				m_Position = end;
			}
		}
	}

	bool AudioStream::Read(uint64_t frame, float* sample) const noexcept
	{
		const uint64_t written = m_Written.load(std::memory_order_acquire);
		if (frame >= written || frame < m_First || written - frame > Capacity)
		{
			return false;
		}
		const uint64_t channels = m_Clip->Info.Channels;
		const float* from = m_Ring.data() + (frame % Capacity) * channels;
		sample[0] = from[0];
		sample[1] = from[channels - 1];
		return true;
	}
}
