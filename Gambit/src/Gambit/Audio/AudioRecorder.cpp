#include "gbpch.h"

#include "Gambit/Audio/AudioRecorder.h"

#include "Gambit/ECS/World.h"

#include <algorithm>
#include <cmath>

namespace Gambit
{
	namespace
	{
		double ToLoudness(double squares, uint64_t samples)
		{
			if (samples == 0 || squares <= 0.0)
			{
				return SilentLoudness;
			}
			return std::max(10.0 * std::log10(squares / static_cast<double>(samples)), SilentLoudness);
		}

		void Append(std::vector<std::byte>& file, uint64_t value, int bytes)
		{
			for (int index = 0; index < bytes; ++index)
			{
				file.push_back(static_cast<std::byte>((value >> (8 * index)) & 0xFF));
			}
		}

		void Append(std::vector<std::byte>& file, std::string_view text)
		{
			for (const char character : text)
			{
				file.push_back(static_cast<std::byte>(character));
			}
		}
	}

	Result<Scope<AudioRecorder>> AudioRecorder::Create(const AudioRecorderSettings& settings)
	{
		if (settings.SimulationHz == 0)
		{
			return Error("a recording needs a tick rate");
		}
		AudioMixerSettings mixer;
		mixer.SampleRate = settings.SampleRate;
		mixer.MaxVoices = settings.MaxVoices;
		Result<Scope<AudioMixer>> created = AudioMixer::Create(mixer);
		if (!created)
		{
			return created.GetError();
		}
		return Scope<AudioRecorder>(new AudioRecorder(settings, std::move(*created)));
	}

	Result<void> AudioRecorder::Capture(World& world)
	{
		if (m_Ticks >= static_cast<uint64_t>(MaxSeconds) * m_Settings.SimulationHz)
		{
			return Error::Format("a recording is at most {} seconds long", MaxSeconds);
		}
		ExtractAudioScene(world, m_Scene);
		m_Mixer->Update(m_Scene);
		// Whole frames, without rounding errors that add up.
		const uint64_t end = (m_Ticks + 1) * m_Settings.SampleRate / m_Settings.SimulationHz;
		++m_Ticks;
		uint64_t at = GetFrameCount();
		m_Samples.resize(end * AudioMixer::Channels);
		while (at < end)
		{
			const uint64_t second = at / m_Settings.SampleRate;
			const uint64_t frames = std::min(end, (second + 1) * m_Settings.SampleRate) - at;
			float* output = m_Samples.data() + at * AudioMixer::Channels;
			const uint64_t limited = m_Mixer->GetStats().LimitedFrames;
			m_Mixer->Render(output, static_cast<uint32_t>(frames));
			if (second >= m_Seconds.size())
			{
				m_Seconds.resize(second + 1);
				m_SecondSquares.resize(second + 1, 0.0);
			}
			AudioLevels& levels = m_Seconds[second];
			levels.Limited += m_Mixer->GetStats().LimitedFrames - limited;
			for (uint64_t index = 0; index < frames * AudioMixer::Channels; ++index)
			{
				levels.Peak = std::max(levels.Peak, std::abs(output[index]));
				m_SecondSquares[second] += static_cast<double>(output[index]) * output[index];
			}
			at += frames;
			levels.Loudness =
				ToLoudness(m_SecondSquares[second], (at - second * m_Settings.SampleRate) * AudioMixer::Channels);
		}
		return {};
	}

	AudioLevels AudioRecorder::GetLevels() const
	{
		AudioLevels whole;
		double squares = 0.0;
		for (size_t second = 0; second < m_Seconds.size(); ++second)
		{
			whole.Peak = std::max(whole.Peak, m_Seconds[second].Peak);
			whole.Limited += m_Seconds[second].Limited;
			squares += m_SecondSquares[second];
		}
		whole.Loudness = ToLoudness(squares, m_Samples.size());
		return whole;
	}

	std::vector<std::byte> AudioRecorder::EncodeWav() const
	{
		const uint64_t bytes = m_Samples.size() * 2;
		std::vector<std::byte> file;
		file.reserve(44 + bytes);
		Append(file, "RIFF");
		Append(file, 36 + bytes, 4);
		Append(file, "WAVEfmt ");
		Append(file, 16, 4);
		Append(file, 1, 2); // PCM
		Append(file, AudioMixer::Channels, 2);
		Append(file, m_Settings.SampleRate, 4);
		Append(file, static_cast<uint64_t>(m_Settings.SampleRate) * AudioMixer::Channels * 2, 4);
		Append(file, AudioMixer::Channels * 2, 2);
		Append(file, 16, 2);
		Append(file, "data");
		Append(file, bytes, 4);
		for (const float sample : m_Samples)
		{
			const auto value = static_cast<int16_t>(std::lround(std::clamp(sample, -1.0f, 1.0f) * 32767.0f));
			Append(file, static_cast<uint16_t>(value), 2);
		}
		return file;
	}
}
