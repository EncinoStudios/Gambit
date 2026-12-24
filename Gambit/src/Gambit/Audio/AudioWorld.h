#pragma once

#include "Gambit/Audio/AudioClip.h"
#include "Gambit/Audio/AudioSettings.h"
#include "Gambit/Audio/AudioSpatial.h"
#include "Gambit/Audio/Components/AudioComponents.h"
#include "Gambit/Core/Result.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/ECS/WorldResource.h"

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace Gambit
{
	class AssetManager;

	// The longest a fade takes, in seconds.
	inline constexpr float MaxAudioFade = 3600.0f;

	// A value on its way to another, advanced with the tick.
	struct AudioRamp
	{
		float From = 1.0f;
		float To = 1.0f;
		double Duration = 0.0; // seconds; 0: arrived
		double Elapsed = 0.0;

		[[nodiscard]] float Get() const noexcept;
		[[nodiscard]] bool IsRunning() const noexcept { return Duration > 0.0 && Elapsed < Duration; }
		// From where it is now to `target`, over `seconds`; 0 arrives at once.
		void Start(float target, double seconds) noexcept;
		void Advance(double seconds) noexcept;
	};

	// What happens when a fade out of a sound arrives.
	enum class AudioFadeEnd : uint8_t
	{
		Keep,
		Stop,
		Pause
	};

	// How a sound without an entity is played (Audio.PlayOneShot).
	struct AudioPlayOptions
	{
		std::optional<glm::vec3> Position; // none: not spatial
		float Volume = 1.0f;
		float Pitch = 1.0f;
		AudioBus Bus = AudioBus::SFX;
		bool Loop = false;
		bool Persist = false; // goes on when World:LoadScene replaces the scene
		float FadeIn = 0.0f;  // seconds
		AudioDistance Distance;
		int32_t Priority = 128;
	};

	// A sound without an entity: state of the simulation.
	struct AudioSound
	{
		uint32_t Id = 0;
		UUID Clip;
		double Time = 0.0;
		bool Paused = false;
		bool Running = false; // it has played a tick: the one a sound starts in does not advance it
		bool Music = false;   // started with PlayMusic: the next piece of music replaces it
		uint32_t Serial = 0;  // another one when it jumps
		float Pitch = 1.0f;
		AudioRamp Volume;
		AudioRamp Fade;
		AudioFadeEnd FadeEnd = AudioFadeEnd::Keep;
		AudioBus Bus = AudioBus::SFX;
		bool Loop = false;
		bool Persist = false;
		bool Spatial = false;
		glm::vec3 Position{ 0.0f };
		glm::vec3 PreviousPosition{ 0.0f }; // of the last tick; for the Doppler effect only
		glm::vec3 Velocity{ 0.0f };
		AudioDistance Distance;
		int32_t Priority = 128;
	};

	// What is remembered of an AudioSource from one tick to the next.
	struct AudioSourceState
	{
		uint32_t Serial = 0; // another one when it starts, jumps or finishes
		bool Running = false;
		AudioRamp Fade;
		AudioFadeEnd FadeEnd = AudioFadeEnd::Keep;
		std::optional<glm::vec3> PreviousPosition; // for the Doppler effect only
		glm::vec3 Velocity{ 0.0f };
	};

	// The sound of a simulation that no component shows (D-157): sounds without an entity, fades and the bus volumes.
	// Hashed and copied with the world.
	class AudioWorld final : public IWorldResource
	{
	public:
		// The most sounds without an entity at once: more is a script that starts them without end.
		static constexpr size_t MaxSounds = 4096;

		// `assets` may be null (no clip can then be loaded); it must outlive the world.
		AudioWorld(AssetManager* assets, const AudioSettings& settings);

		[[nodiscard]] static AudioWorld* Find(const World& world) noexcept { return world.FindResource<AudioWorld>(); }

		[[nodiscard]] Scope<IWorldResource> Clone() const override;
		void Reset() override;
		[[nodiscard]] std::span<const std::string> GetProblems() const noexcept override { return m_Problems; }
		[[nodiscard]] bool HashState(Hasher& hasher) const override;

		// The clip's sound as the asset manager has it now; null when it cannot be loaded, which is a problem.
		[[nodiscard]] Ref<const AudioData> FindClip(UUID clip);
		[[nodiscard]] const AudioSettings& GetSettings() const noexcept { return m_Settings; }

		// ---- Sources. The entity must have an AudioSource; `fade` is in seconds. ----

		void Play(World& world, Entity entity, float fade = 0.0f); // from the start
		void Stop(Entity entity, float fade = 0.0f);               // Time goes back to 0
		void Pause(Entity entity, float fade = 0.0f);              // Time stays
		void Resume(Entity entity, float fade = 0.0f);
		void Seek(Entity entity, double seconds);

		// ---- Sounds without an entity ----

		// Returns the Id of the new sound; fails when the clip cannot be loaded or there are too many sounds.
		[[nodiscard]] Result<uint32_t> PlayOneShot(UUID clip, const AudioPlayOptions& options);
		// Music on the Music bus, looping unless the options say otherwise, that replaces the music that plays: the old
		// piece fades out and the new one in over `options.FadeIn` seconds.
		[[nodiscard]] Result<uint32_t> PlayMusic(UUID clip, AudioPlayOptions options);
		// nullptr when the sound is over.
		[[nodiscard]] AudioSound* FindSound(uint32_t id) noexcept;
		[[nodiscard]] const std::vector<AudioSound>& GetSounds() const noexcept { return m_Sounds; }
		void StopSound(uint32_t id, float fade = 0.0f);
		void PauseSound(uint32_t id, float fade = 0.0f);
		void ResumeSound(uint32_t id, float fade = 0.0f);
		void SeekSound(uint32_t id, double seconds);
		// Stops every sound, of one bus when `bus` is given: sources and sounds without an entity.
		void StopAll(World& world, std::optional<AudioBus> bus, float fade = 0.0f);

		// ---- Buses ----

		void SetBusVolume(AudioBus bus, float volume, float fade = 0.0f);
		[[nodiscard]] float GetBusVolume(AudioBus bus) const noexcept
		{
			return m_Buses[static_cast<size_t>(bus)].Get();
		}

		// ---- The simulation ----

		// One tick of `seconds`: advances sources, sounds and fades and reports the ones that finished.
		void Advance(World& world, double seconds);
		// World:LoadScene replaces the entities: sounds that do not persist end, sources start anew.
		void OnSceneLoad();

		[[nodiscard]] const AudioSourceState* FindSourceState(UUID entity) const;
		// Where the world is heard from, as of the last tick.
		[[nodiscard]] const AudioListenerPose& GetListener() const noexcept { return m_Listener; }

		// Records a problem once (the first 100).
		void Report(std::string problem);

	private:
		AudioSourceState& GetState(UUID entity) { return m_Sources[entity]; }
		void AdvanceSources(World& world, double seconds);
		void AdvanceSounds(World& world, double seconds);
		void UpdateListener(World& world, double seconds);

		AssetManager* m_Assets = nullptr;
		AudioSettings m_Settings;
		std::map<UUID, AudioSourceState> m_Sources;
		std::vector<AudioSound> m_Sounds; // by ascending Id
		uint32_t m_LastSound = 0;
		uint32_t m_LastSerial = 0; // of jumps: a serial is never used twice
		std::array<AudioRamp, AudioBusCount> m_Buses;
		AudioListenerPose m_Listener;
		UUID m_ListenerEntity; // another one has no velocity yet
		std::optional<glm::vec3> m_PreviousListener;
		std::vector<std::string> m_Problems;
		std::set<std::string, std::less<>> m_Reported;
	};

	// The place of a time in a looping sound: past LoopEnd it goes back into [LoopStart, LoopEnd).
	[[nodiscard]] double WrapAudioTime(const AudioData& clip, double seconds) noexcept;
}
