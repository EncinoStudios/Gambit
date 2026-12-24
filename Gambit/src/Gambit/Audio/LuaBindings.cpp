#include "gbpch.h"

#include "Gambit/Audio/LuaBindings.h"

#include "Gambit/Audio/AudioClip.h"
#include "Gambit/Audio/AudioWorld.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <algorithm>
#include <cmath>

namespace Gambit
{
	namespace
	{
		// Work units (CountScriptWork): a call looks up components and clips; StopAll walks the world.
		constexpr uint64_t CallWork = 50;

		constexpr std::pair<std::string_view, AudioBus> Buses[] = { { "Master", AudioBus::Master },
			                                                        { "Music", AudioBus::Music },
			                                                        { "SFX", AudioBus::SFX },
			                                                        { "Voice", AudioBus::Voice },
			                                                        { "UI", AudioBus::UI } };
		constexpr std::pair<std::string_view, AudioDistanceModel> DistanceModels[] = {
			{ "None", AudioDistanceModel::None },
			{ "Inverse", AudioDistanceModel::Inverse },
			{ "Linear", AudioDistanceModel::Linear },
			{ "Exponential", AudioDistanceModel::Exponential }
		};

		// A sound without an entity as scripts hold it: by Id, so a handle of a sound that is over does nothing.
		struct ScriptSound
		{
			ScriptEngine* Engine = nullptr;
			uint32_t Id = 0;
		};

		AudioWorld& RequireAudio(ScriptEngine& engine, std::string_view function, uint64_t work = CallWork)
		{
			CountScriptWork(engine, work);
			World* world = engine.GetWorld();
			AudioWorld* audio = world != nullptr ? AudioWorld::Find(*world) : nullptr;
			if (audio == nullptr)
			{
				ThrowScriptError("{}: this world has no audio", function);
			}
			return *audio;
		}

		float CheckRange(double value, std::string_view what, double min, double max)
		{
			if (!(value >= min && value <= max))
			{
				ThrowScriptError("{} must be a number from {} to {}", what, min, max);
			}
			return static_cast<float>(value);
		}

		float CheckPitch(double value, std::string_view what)
		{
			if (!(value > 0.0 && value <= MaxAudioPitch))
			{
				ThrowScriptError("{} must be a number above 0 and at most {}", what, MaxAudioPitch);
			}
			return static_cast<float>(value);
		}

		float CheckFade(const sol::object& value, std::string_view function)
		{
			const std::optional<double> fade =
				GetOptionalArgument<double>(value, std::format("{}: fade", function), "a number");
			return fade ? CheckRange(*fade, std::format("{}: fade", function), 0.0, MaxAudioFade) : 0.0f;
		}

		template<typename T, size_t N>
		T CheckName(std::string_view name, const std::pair<std::string_view, T> (&names)[N], std::string_view what)
		{
			for (const auto& [known, value] : names)
			{
				if (known == name)
				{
					return value;
				}
			}
			std::string list;
			for (const auto& [known, value] : names)
			{
				list += std::format("{}\"{}\"", list.empty() ? "" : ", ", known);
			}
			ThrowScriptError("{}: '{}' is none of {}", what, name, list);
		}

		struct Source
		{
			AudioWorld* Audio = nullptr;
			Entity Self;
		};

		Source RequireSource(ScriptEngine& engine, const ScriptEntity& entity, std::string_view function)
		{
			AudioWorld& audio = RequireAudio(engine, function);
			const Entity self = ResolveEntity(engine, entity);
			if (!Entity(self).HasComponent<AudioSourceComponent>())
			{
				ThrowScriptError("{}: '{}' has no AudioSource", function, self.GetName());
			}
			return { &audio, self };
		}

		// The source of a function that starts it: its clip must be one that plays.
		Source RequirePlayableSource(ScriptEngine& engine, const ScriptEntity& entity, std::string_view function)
		{
			Source source = RequireSource(engine, entity, function);
			const AudioSourceComponent& component = source.Self.GetComponent<AudioSourceComponent>();
			if (!component.Clip.IsValid() || source.Audio->FindClip(component.Clip) == nullptr)
			{
				ThrowScriptError(
					"{}: the AudioSource of '{}' has no clip that can be loaded", function, source.Self.GetName());
			}
			return source;
		}

		UUID RequireClip(ScriptEngine& engine, std::string_view reference, std::string_view function)
		{
			return RequireAsset<AudioClip>(engine, reference, function)->GetHandle();
		}

		AudioPlayOptions ReadPlayOptions(const sol::object& value, std::string_view function, bool music)
		{
			AudioPlayOptions options;
			options.Loop = music;
			if (!value.valid())
			{
				return options;
			}
			const std::string what = std::format("{}: options", function);
			if (value.get_type() != sol::type::table)
			{
				ThrowScriptError("{}: expected a table", what);
			}
			const sol::table table = value.as<sol::table>();
			for (const auto& [key, member] : table)
			{
				if (key.get_type() != sol::type::string)
				{
					ThrowScriptError("{}: unknown key", what);
				}
				const std::string name = key.template as<std::string>();
				const std::string named = std::format("{}.{}", what, name);
				const sol::object entry = member;
				const auto number = [&] { return *GetOptionalArgument<double>(entry, named, "a number"); };
				const auto boolean = [&] { return *GetOptionalArgument<bool>(entry, named, "a boolean"); };
				const auto text = [&] { return *GetOptionalArgument<std::string>(entry, named, "a string"); };
				if (name == "Volume")
				{
					options.Volume = CheckRange(number(), named, 0.0, MaxAudioVolume);
				}
				else if (name == "Pitch")
				{
					options.Pitch = CheckPitch(number(), named);
				}
				else if (name == "Fade")
				{
					options.FadeIn = CheckRange(number(), named, 0.0, MaxAudioFade);
				}
				else if (name == "Loop")
				{
					options.Loop = boolean();
				}
				else if (name == "Persist")
				{
					options.Persist = boolean();
				}
				else if (name == "Position" && !music)
				{
					const glm::vec3 position = GetOptionalArgument<ScriptVec3>(entry, named, "a Vec3")->Get();
					if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
					{
						ThrowScriptError("{} must be finite", named);
					}
					options.Position = position;
				}
				else if (name == "Bus" && !music)
				{
					options.Bus = CheckName(text(), Buses, named);
				}
				else if (name == "DistanceModel" && !music)
				{
					options.Distance.Model = CheckName(text(), DistanceModels, named);
				}
				else if (name == "MinDistance" && !music)
				{
					options.Distance.Min = CheckRange(number(), named, 0.001, MaxAudioDistance);
				}
				else if (name == "MaxDistance" && !music)
				{
					options.Distance.Max = CheckRange(number(), named, 0.001, MaxAudioDistance);
				}
				else if (name == "Rolloff" && !music)
				{
					options.Distance.Rolloff = CheckRange(number(), named, 0.0, 100.0);
				}
				else if (name == "Priority")
				{
					const std::optional<int64_t> priority = ToInteger(entry);
					if (!priority || *priority < 0 || *priority > 255)
					{
						ThrowScriptError("{} must be an integer from 0 to 255", named);
					}
					options.Priority = static_cast<int32_t>(*priority);
				}
				else
				{
					ThrowScriptError(
						"{}: unknown key '{}' (known keys: {})", what, name,
						music ? "Volume, Pitch, Fade, Loop, Persist, Priority"
							  : "Position, Volume, Pitch, Bus, Loop, Fade, Persist, DistanceModel, MinDistance, "
								"MaxDistance, Rolloff, Priority");
				}
			}
			if (options.Distance.Max < options.Distance.Min)
			{
				ThrowScriptError("{}: MaxDistance must not be below MinDistance", what);
			}
			return options;
		}

		sol::object MakeSound(
			sol::this_state state, ScriptEngine* engine, const Result<uint32_t>& started, std::string_view function)
		{
			if (!started)
			{
				ThrowScriptError("{}: {}", function, started.GetError().Message);
			}
			return sol::make_object(state, ScriptSound{ engine, *started });
		}

		void BindSound(ScriptBindingContext& context)
		{
			sol::usertype<ScriptSound> type = context.NewType<ScriptSound>("AudioSound", sol::no_constructor);
			type["Id"] = sol::readonly_property([](const ScriptSound& self) { return self.Id; });
			type["Stop"] = [](const ScriptSound& self, sol::object fade) {
				const float seconds = CheckFade(fade, "AudioSound:Stop");
				RequireAudio(*self.Engine, "AudioSound:Stop").StopSound(self.Id, seconds);
			};
			type["Pause"] = [](const ScriptSound& self, sol::object fade) {
				const float seconds = CheckFade(fade, "AudioSound:Pause");
				RequireAudio(*self.Engine, "AudioSound:Pause").PauseSound(self.Id, seconds);
			};
			type["Resume"] = [](const ScriptSound& self, sol::object fade) {
				const float seconds = CheckFade(fade, "AudioSound:Resume");
				RequireAudio(*self.Engine, "AudioSound:Resume").ResumeSound(self.Id, seconds);
			};
			type["IsPlaying"] = [](const ScriptSound& self) {
				const AudioSound* sound = RequireAudio(*self.Engine, "AudioSound:IsPlaying").FindSound(self.Id);
				return sound != nullptr && !sound->Paused;
			};
			type["GetTime"] = [](const ScriptSound& self) -> std::optional<double> {
				const AudioSound* sound = RequireAudio(*self.Engine, "AudioSound:GetTime").FindSound(self.Id);
				return sound != nullptr ? std::optional<double>(sound->Time) : std::nullopt;
			};
			type["Seek"] = [](const ScriptSound& self, double seconds) {
				CheckRange(seconds, "AudioSound:Seek: seconds", 0.0, static_cast<double>(MaxAudioSeconds));
				RequireAudio(*self.Engine, "AudioSound:Seek").SeekSound(self.Id, seconds);
			};
			type["SetVolume"] = [](const ScriptSound& self, double volume, sol::object fade) {
				const float to = CheckRange(volume, "AudioSound:SetVolume: volume", 0.0, MaxAudioVolume);
				const float seconds = CheckFade(fade, "AudioSound:SetVolume");
				if (AudioSound* sound = RequireAudio(*self.Engine, "AudioSound:SetVolume").FindSound(self.Id))
				{
					sound->Volume.Start(to, seconds);
				}
			};
			type["SetPitch"] = [](const ScriptSound& self, double pitch) {
				const float to = CheckPitch(pitch, "AudioSound:SetPitch: pitch");
				if (AudioSound* sound = RequireAudio(*self.Engine, "AudioSound:SetPitch").FindSound(self.Id))
				{
					sound->Pitch = to;
				}
			};
			type["SetPosition"] = [](const ScriptSound& self, const ScriptVec3& position) {
				const glm::vec3 to = position.Get();
				if (!std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z))
				{
					ThrowScriptError("AudioSound:SetPosition: position must be finite");
				}
				if (AudioSound* sound = RequireAudio(*self.Engine, "AudioSound:SetPosition").FindSound(self.Id))
				{
					sound->Spatial = true;
					sound->Position = to;
				}
			};
		}

		void BindAudio(ScriptBindingContext& context)
		{
			BindSound(context);
			ScriptEngine* engine = &context.GetEngine();
			sol::table table = context.GetLua().create_named_table("Audio");

			table["Play"] = [engine](const ScriptEntity& entity, sol::object fade) {
				const float seconds = CheckFade(fade, "Audio.Play");
				const Source source = RequirePlayableSource(*engine, entity, "Audio.Play");
				source.Audio->Play(*engine->GetWorld(), source.Self, seconds);
			};
			table["Stop"] = [engine](const ScriptEntity& entity, sol::object fade) {
				const float seconds = CheckFade(fade, "Audio.Stop");
				const Source source = RequireSource(*engine, entity, "Audio.Stop");
				source.Audio->Stop(source.Self, seconds);
			};
			table["Pause"] = [engine](const ScriptEntity& entity, sol::object fade) {
				const float seconds = CheckFade(fade, "Audio.Pause");
				const Source source = RequireSource(*engine, entity, "Audio.Pause");
				source.Audio->Pause(source.Self, seconds);
			};
			table["Resume"] = [engine](const ScriptEntity& entity, sol::object fade) {
				const float seconds = CheckFade(fade, "Audio.Resume");
				const Source source = RequirePlayableSource(*engine, entity, "Audio.Resume");
				source.Audio->Resume(source.Self, seconds);
			};
			table["Seek"] = [engine](const ScriptEntity& entity, double seconds) {
				CheckRange(seconds, "Audio.Seek: seconds", 0.0, static_cast<double>(MaxAudioSeconds));
				const Source source = RequireSource(*engine, entity, "Audio.Seek");
				source.Audio->Seek(source.Self, seconds);
			};
			table["PlayOneShot"] =
				[engine](sol::this_state state, std::string_view clip, sol::object options) -> sol::object {
				constexpr std::string_view Function = "Audio.PlayOneShot";
				const AudioPlayOptions read = ReadPlayOptions(options, Function, false);
				AudioWorld& audio = RequireAudio(*engine, Function);
				const UUID handle = RequireClip(*engine, clip, Function);
				return MakeSound(state, engine, audio.PlayOneShot(handle, read), Function);
			};
			table["PlayMusic"] =
				[engine](sol::this_state state, std::string_view clip, sol::object options) -> sol::object {
				constexpr std::string_view Function = "Audio.PlayMusic";
				const AudioPlayOptions read = ReadPlayOptions(options, Function, true);
				AudioWorld& audio = RequireAudio(*engine, Function);
				const UUID handle = RequireClip(*engine, clip, Function);
				return MakeSound(state, engine, audio.PlayMusic(handle, read), Function);
			};
			table["StopAll"] = [engine](sol::object bus, sol::object fade) {
				const std::optional<std::string> name =
					GetOptionalArgument<std::string>(bus, "Audio.StopAll: bus", "a string");
				const float seconds = CheckFade(fade, "Audio.StopAll");
				std::optional<AudioBus> only;
				if (name)
				{
					only = CheckName(*name, Buses, "Audio.StopAll: bus");
				}
				World* world = engine->GetWorld();
				AudioWorld& audio =
					RequireAudio(*engine, "Audio.StopAll", CallWork + (world != nullptr ? world->GetEntityCount() : 0));
				audio.StopAll(*world, only, seconds);
			};
			table["SetBusVolume"] = [engine](std::string_view bus, double volume, sol::object fade) {
				const AudioBus which = CheckName(bus, Buses, "Audio.SetBusVolume: bus");
				const float to = CheckRange(volume, "Audio.SetBusVolume: volume", 0.0, MaxAudioVolume);
				const float seconds = CheckFade(fade, "Audio.SetBusVolume");
				RequireAudio(*engine, "Audio.SetBusVolume").SetBusVolume(which, to, seconds);
			};
			table["GetBusVolume"] = [engine](std::string_view bus) {
				const AudioBus which = CheckName(bus, Buses, "Audio.GetBusVolume: bus");
				return RequireAudio(*engine, "Audio.GetBusVolume").GetBusVolume(which);
			};
			table["GetDuration"] = [engine](std::string_view clip) {
				CountScriptWork(*engine, CallWork);
				return RequireAsset<AudioClip>(*engine, clip, "Audio.GetDuration")->GetData()->GetDuration();
			};
		}

		void DocumentAudio(ApiRegistry& registry)
		{
			const auto function = [&](std::string_view name, std::string_view signature, std::string_view description,
			                          std::string_view example) {
				registry.Document(name, ApiEntryKind::Function, signature, description, example);
			};
			const auto method = [&](std::string_view name, std::string_view signature, std::string_view description,
			                        std::string_view example) {
				registry.Document(name, ApiEntryKind::Method, signature, description, example);
			};
			registry.Document(
				"Audio", ApiEntryKind::Table, "Audio",
				"Sounds of AudioSources and sounds without an entity (docs/guides/Audio.md). Playback is simulation "
				"state that advances with the tick, the same with and without a sound device. A sound that reaches its "
				"end is a world event: world:Events(\"AudioFinished\"). Buses: \"Master\", \"Music\", \"SFX\", "
				"\"Voice\", \"UI\"; fades and times are in seconds.",
				"Audio.PlayOneShot(\"Assets/Audio/Step.wav\", { Position = entity.Transform.Translation })");
			function(
				"Audio.Play", "Audio.Play(entity: Entity, fade?: number)",
				"Plays the clip of the entity's AudioSource from the start, fading in over `fade` seconds.",
				"Audio.Play(radio, 0.5)");
			function(
				"Audio.Stop", "Audio.Stop(entity: Entity, fade?: number)",
				"Stops the AudioSource, at once or after fading out, and takes its Time back to 0.",
				"Audio.Stop(radio, 2)");
			function(
				"Audio.Pause", "Audio.Pause(entity: Entity, fade?: number)", "Holds the AudioSource where it is.",
				"Audio.Pause(radio)");
			function(
				"Audio.Resume", "Audio.Resume(entity: Entity, fade?: number)",
				"Goes on where the AudioSource was paused.", "Audio.Resume(radio)");
			function(
				"Audio.Seek", "Audio.Seek(entity: Entity, seconds: number)",
				"Jumps to a time of the AudioSource's clip.", "Audio.Seek(radio, 12)");
			function(
				"Audio.PlayOneShot",
				"Audio.PlayOneShot(clip: string, options?: { Position?: Vec3, Volume?: number, Pitch?: number, Bus?: "
				"string, Loop?: boolean, Fade?: number, Persist?: boolean, DistanceModel?: string, MinDistance?: "
				"number, MaxDistance?: number, Rolloff?: number, Priority?: integer }) -> AudioSound",
				"Plays a clip (its path or handle) without an entity, on the SFX bus unless told otherwise; with a "
				"Position it is heard from there. With Persist it goes on through World:LoadScene.",
				"local engine = Audio.PlayOneShot(\"Assets/Audio/Hum.wav\", { Loop = true, Volume = 0.5 })");
			function(
				"Audio.PlayMusic",
				"Audio.PlayMusic(clip: string, options?: { Volume?: number, Pitch?: number, Loop?: boolean, Fade?: "
				"number, Persist?: boolean, Priority?: integer }) -> AudioSound",
				"Plays a piece on the Music bus, looping, in place of the music that plays: over Fade seconds the old "
				"one fades out while the new one fades in. The piece that plays already just goes on.",
				"Audio.PlayMusic(\"Assets/Audio/Night.ogg\", { Fade = 3, Persist = true })");
			function(
				"Audio.StopAll", "Audio.StopAll(bus?: string, fade?: number)",
				"Stops every sound, or those of one bus; \"Master\" is all of them.", "Audio.StopAll(\"SFX\", 0.2)");
			function(
				"Audio.SetBusVolume", "Audio.SetBusVolume(bus: string, volume: number, fade?: number)",
				"The volume of a bus (linear, 1 as authored), reached over `fade` seconds. The player's own volume "
				"settings apply on top and cannot be read.",
				"Audio.SetBusVolume(\"Music\", 0.2, 1)");
			function(
				"Audio.GetBusVolume", "Audio.GetBusVolume(bus: string) -> number",
				"The volume a script or the project gave the bus, now.", "local music = Audio.GetBusVolume(\"Music\")");
			function(
				"Audio.GetDuration", "Audio.GetDuration(clip: string) -> number", "The length of a clip in seconds.",
				"local length = Audio.GetDuration(\"Assets/Audio/Step.wav\")");

			registry.Document(
				"AudioSound", ApiEntryKind::Type, "AudioSound",
				"A sound without an entity (Audio.PlayOneShot, Audio.PlayMusic). Once it is over, what is asked of it "
				"does nothing.",
				"local sound = Audio.PlayOneShot(\"Assets/Audio/Hum.wav\")");
			registry.Document(
				"AudioSound.Id", ApiEntryKind::Property, "AudioSound.Id: integer",
				"What the AudioFinished event names it by (Sound).", "local id = sound.Id");
			method("AudioSound:Stop", "AudioSound:Stop(fade?: number)", "Ends the sound.", "sound:Stop(0.5)");
			method("AudioSound:Pause", "AudioSound:Pause(fade?: number)", "Holds the sound.", "sound:Pause()");
			method("AudioSound:Resume", "AudioSound:Resume(fade?: number)", "Goes on after a pause.", "sound:Resume()");
			method(
				"AudioSound:IsPlaying", "AudioSound:IsPlaying() -> boolean", "Whether it exists and is not paused.",
				"if not sound:IsPlaying() then sound = nil end");
			method(
				"AudioSound:GetTime", "AudioSound:GetTime() -> number?",
				"Seconds within the clip; nil once it is over.", "local time = sound:GetTime()");
			method("AudioSound:Seek", "AudioSound:Seek(seconds: number)", "Jumps to a time.", "sound:Seek(2)");
			method(
				"AudioSound:SetVolume", "AudioSound:SetVolume(volume: number, fade?: number)",
				"Changes its volume, over `fade` seconds.", "sound:SetVolume(0.2, 1)");
			method(
				"AudioSound:SetPitch", "AudioSound:SetPitch(pitch: number)", "How fast it plays, above 0.",
				"sound:SetPitch(1.5)");
			method(
				"AudioSound:SetPosition", "AudioSound:SetPosition(position: Vec3)",
				"Moves it; a sound without a position gets one.", "sound:SetPosition(Vec3(2, 0, 0))");
		}
	}

	void PushAudioSound(lua_State* state, ScriptEngine& engine, uint32_t id)
	{
		sol::stack::push(state, ScriptSound{ &engine, id });
	}

	void RegisterAudioScriptApi(ApiRegistry& registry)
	{
		registry.RegisterBinder("Audio", &BindAudio);
		DocumentAudio(registry);
	}
}
