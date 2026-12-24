#include "gbpch.h"

#include "Gambit/Audio/AudioRecorder.h"
#include "Gambit/Automation/BuiltinCommands.h"
#include "Gambit/Automation/Commands/CommandSupport.h"
#include "Gambit/Core/LogSinks.h"
#include "Gambit/Scripting/ScriptEngine.h"

namespace Gambit::Commands
{
	namespace
	{
		using namespace CommandSupport;

		constexpr int64_t MaxTicks = 1'000'000;

		Json LevelsJson(const AudioLevels& levels)
		{
			Json json = Json::object();
			json["peak"] = levels.Peak;
			json["loudness"] = levels.Loudness;
			json["clipped"] = levels.Limited;
			return json;
		}

		// Where sim.run writes its sound: a new .wav file of the project (normalized).
		Result<std::string> SoundPath(EditorContext& context, const Json& arguments)
		{
			if (context.IsDryRun())
			{
				return MakeCommandError(CommandErrorCode::Unsupported, "a dry run writes no sound file");
			}
			Result<std::string> path = FileSystem::NormalizePath(GetString(arguments, "audio"));
			if (!path)
			{
				return MakeCommandError(CommandErrorCode::InvalidArguments, path.GetError().Message);
			}
			if (!path->ends_with(".wav") || FileSystem::IsAbsolutePath(*path))
			{
				return MakeCommandError(
					CommandErrorCode::InvalidArguments, "audio must be a .wav file below the project directory");
			}
			if (!GetBool(arguments, "overwrite", false) && context.GetProject()->GetVFS().Exists(*path))
			{
				return MakeCommandError(
					CommandErrorCode::AlreadyExists, std::format("'{}' exists (pass overwrite to replace it)", *path));
			}
			return path;
		}

		CommandResult SimRun(EditorContext& context, const Json& arguments)
		{
			const SceneDocument& scene = *context.GetActiveScene();
			const TypeRegistry& types = context.GetTypeRegistry();

			std::vector<const ComponentInfo*> dumped;
			if (Has(arguments, "components"))
			{
				for (const Json& name : arguments.at("components"))
				{
					Result<const ComponentInfo*> info = FindComponentType(types, name.get<std::string>());
					if (!info)
					{
						return Fail(info.GetError());
					}
					dumped.push_back(*info);
				}
			}

			// The simulation runs on a copy that starts like the scene loaded from its file would (D-020), exactly as
			// editor play starts it.
			const uint64_t seed = Has(arguments, "seed") ? GetUnsigned(arguments, "seed") : scene.Scene->GetSeed();
			Result<Scope<World>> created = context.CreateSimulationWorld(*scene.Scene, seed);
			if (!created)
			{
				return Fail(created.GetError());
			}
			World& world = **created;

			const uint32_t hz = context.GetProject()->GetSettings().SimulationHz;
			const TimeStep step(1.0f / static_cast<float>(hz));
			const auto ticks = static_cast<uint64_t>(GetInteger(arguments, "ticks"));
			const bool recordHashes = GetBool(arguments, "hashes", false);

			// The sound of the run, pulled from the mixer in step with the ticks (D-159).
			Scope<AudioRecorder> recorder;
			std::string soundPath;
			if (Has(arguments, "audio"))
			{
				Result<std::string> path = SoundPath(context, arguments);
				if (!path)
				{
					return Fail(path.GetError());
				}
				soundPath = std::move(*path);
				if (ticks > static_cast<uint64_t>(AudioRecorder::MaxSeconds) * hz)
				{
					return Fail(
						CommandErrorCode::InvalidArguments,
						std::format("a recording is at most {} seconds long", AudioRecorder::MaxSeconds));
				}
				AudioRecorderSettings settings;
				settings.SimulationHz = hz;
				settings.MaxVoices = context.GetProject()->GetSettings().Audio.MaxVoices;
				Result<Scope<AudioRecorder>> made = AudioRecorder::Create(settings);
				if (!made)
				{
					return Fail(made.GetError());
				}
				recorder = std::move(*made);
			}

			Json data = Json::object();
			data["initialHash"] = HexText(world.ComputeStateHash());
			Json hashes = Json::array();
			for (uint64_t tick = 0; tick < ticks; ++tick)
			{
				world.Tick(step, SimulationMode::Play);
				if (recorder != nullptr)
				{
					if (Result<void> captured = recorder->Capture(world); !captured)
					{
						return Fail(captured.GetError());
					}
				}
				if (recordHashes)
				{
					hashes.push_back(HexText(world.ComputeStateHash()));
				}
			}
			data["ticks"] = ticks;
			data["simulationHz"] = hz;
			data["seed"] = seed;
			data["tick"] = world.GetTick();
			data["time"] = world.GetTime();
			data["entityCount"] = world.GetEntityCount();
			const uint64_t finalHash = world.ComputeStateHash();
			data["stateHash"] = HexText(finalHash);
			if (recordHashes)
			{
				data["hashes"] = std::move(hashes);
			}

			if (recorder != nullptr)
			{
				const std::vector<std::byte> file = recorder->EncodeWav();
				if (Result<void> written =
				        context.GetProject()->GetVFS().Write(soundPath, std::span<const std::byte>(file));
				    !written)
				{
					return Fail(written.GetError());
				}
				Json audio = LevelsJson(recorder->GetLevels());
				audio["path"] = soundPath;
				audio["sampleRate"] = recorder->GetSampleRate();
				audio["frames"] = recorder->GetFrameCount();
				audio["voicesStarted"] = recorder->GetVoicesStarted();
				Json seconds = Json::array();
				for (const AudioLevels& levels : recorder->GetSeconds())
				{
					seconds.push_back(LevelsJson(levels));
				}
				audio["seconds"] = std::move(seconds);
				data["audio"] = std::move(audio);
			}

			const ScriptEngine* scripts = ScriptEngine::Find(world);
			std::string problems;
			std::vector<std::string> warnings = scene.DroppedOnLoad;
			if (scripts != nullptr)
			{
				data["scriptErrors"] = ScriptErrorsJson(scripts->GetErrors());
				data["loadedScenes"] = Json(scripts->GetLoadedScenes());
				std::ranges::copy_if(
					scripts->GetDataLoss(), std::back_inserter(warnings), [&](const std::string& line) {
						return std::ranges::find(scene.DroppedOnLoad, line) == scene.DroppedOnLoad.end();
					});
				if (!scripts->GetErrors().empty())
				{
					problems = std::format(", {} script errors", scripts->GetErrors().size());
				}
			}

			std::ranges::move(world.GetProblems(), std::back_inserter(warnings));

			if (!dumped.empty())
			{
				Json entities = Json::array();
				std::vector<Entity> pending;
				const std::vector<Entity> roots = world.GetRoots();
				pending.assign(roots.rbegin(), roots.rend());
				while (!pending.empty())
				{
					const Entity entity = pending.back();
					pending.pop_back();
					Json components = Json::object();
					for (const ComponentInfo* info : dumped)
					{
						if (const void* raw = info->GetRaw(world, entity.GetHandle()); raw != nullptr)
						{
							Result<Json> encoded = ComponentJson(*info, raw);
							if (!encoded)
							{
								return Fail(encoded.GetError());
							}
							components[info->GetName()] = std::move(*encoded);
						}
					}
					if (!components.empty())
					{
						Json entry = Json::object();
						entry["uuid"] = entity.GetUUID().ToString();
						entry["name"] = entity.GetName();
						entry["components"] = std::move(components);
						entities.push_back(std::move(entry));
					}
					const std::vector<Entity> children = world.GetChildren(entity);
					pending.insert(pending.end(), children.rbegin(), children.rend());
				}
				data["dump"] = std::move(entities);
			}
			CommandResult result = CommandResult::Success(
				std::move(data),
				std::format("Ran {} ticks at {} Hz: state hash {}{}", ticks, hz, HexText(finalHash), problems));
			result.Warnings = std::move(warnings);
			return result;
		}

		std::optional<LogLevel> ParseLevel(std::string_view name)
		{
			for (const LogLevel level :
			     { LogLevel::Trace, LogLevel::Info, LogLevel::Warn, LogLevel::Error, LogLevel::Critical })
			{
				if (ToString(level) == name)
				{
					return level;
				}
			}
			return std::nullopt;
		}

		CommandResult LogRead(EditorContext& context, const Json& arguments)
		{
			const Ref<RingBufferSink> buffer = context.GetLogBuffer();
			if (buffer == nullptr)
			{
				return Fail(CommandErrorCode::Unsupported, "this host keeps no log history");
			}
			const LogLevel minimum = ParseLevel(GetString(arguments, "level")).value_or(LogLevel::Trace);
			const std::string contains = GetString(arguments, "contains");
			const auto count = static_cast<size_t>(GetInteger(arguments, "count"));

			std::vector<LogEntry> entries = Has(arguments, "after")
				? buffer->SnapshotAfter(static_cast<uint64_t>(GetInteger(arguments, "after")))
				: buffer->Snapshot();
			std::erase_if(entries, [&](const LogEntry& entry) {
				return entry.Level < minimum || !ContainsIgnoreCase(entry.Message, contains);
			});
			if (entries.size() > count)
			{
				entries.erase(entries.begin(), entries.end() - static_cast<std::ptrdiff_t>(count));
			}

			Json list = Json::array();
			uint64_t lastSequence = Has(arguments, "after") ? static_cast<uint64_t>(GetInteger(arguments, "after")) : 0;
			for (const LogEntry& entry : entries)
			{
				Json item = Json::object();
				item["sequence"] = entry.Sequence;
				item["level"] = std::string(ToString(entry.Level));
				item["logger"] = entry.LoggerName;
				item["message"] = entry.Message;
				item["time"] = FormatTimestampUtc(entry.Time);
				list.push_back(std::move(item));
				lastSequence = std::max(lastSequence, entry.Sequence);
			}
			Json data = Json::object();
			data["count"] = list.size();
			data["entries"] = std::move(list);
			data["lastSequence"] = lastSequence;
			data["totalWritten"] = buffer->GetTotalWritten();
			return CommandResult::Success(std::move(data));
		}
	}

	void RegisterSimulationCommands(CommandRegistry& registry)
	{
		RegisterOrDie(
			registry,
			CommandInfo{
				.Name = "sim.run",
				.Summary = "Simulate the active scene headless for a number of fixed ticks",
				.Description =
					"Runs a copy of the scene with the project's scripts from its seed (the scene itself does not "
					"change) "
					"and returns the state hash, which is the same for the same scene and seed on every run (D-011). "
					"Data of the scene, and of the scenes and prefabs that scripts loaded, that no registered type can "
					"read is missing in the simulation: the warnings of the result list it, and what the simulation "
					"could not use, such as a collider without a body or a joint whose other end is missing.",
				.Arguments = { IntegerArg("ticks", "Number of fixed ticks to run (at the project's simulation rate)")
		                           .WithRange(0, MaxTicks)
		                           .Require(),
		                       UnsignedArg("seed", "Seed of the random generator (default: the scene's seed)"),
		                       BooleanArg("hashes", "Also return the state hash after every tick").WithDefault(false),
		                       ArrayArg(
								   "components", ArgumentType::String,
								   "Component types whose values to return for every entity that has them"),
		                       StringArg(
								   "audio",
								   "Write what the run sounds like to this new .wav file of the project (48 kHz "
								   "stereo, "
								   "at most 600 s of ticks) and report its levels"),
		                       BooleanArg("overwrite", "Replace the sound file if it exists").WithDefault(false) },
				.ResultDescription = "{ ticks, simulationHz, seed, tick, time, entityCount, initialHash, stateHash, "
									 "scriptErrors, loadedScenes, "
									 "hashes?, dump?, audio?: { path, sampleRate, frames, voicesStarted, peak, "
									 "loudness, clipped, seconds: [{ peak, loudness, clipped }] } }",
				.Flags = CommandFlags::RequiresScene,
			},
			SimRun);

		RegisterOrDie(
			registry,
			CommandInfo{
				.Name = "log.read",
				.Summary = "Read the recent log messages of the host",
				.Arguments = { IntegerArg("count", "At most this many entries (the newest)")
		                           .WithRange(1, 1000)
		                           .WithDefault(100),
		                       EnumArg(
								   "level", { "trace", "info", "warn", "error", "critical" },
								   "Only this level and above")
		                           .WithDefault("trace"),
		                       IntegerArg(
								   "after",
								   "Only entries with a sequence number above this one (to read on from lastSequence)")
		                           .WithMinimum(0),
		                       StringArg("contains", "Only messages that contain this text (ignoring case)") },
				.ResultDescription =
					"{ count, entries: [{ sequence, level, logger, message, time }], lastSequence, totalWritten }",
				.Flags = CommandFlags::None,
			},
			LogRead);
	}
}
