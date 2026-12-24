#include "gbpch.h"

#include "Gambit/Animation/LuaBindings.h"

#include "Gambit/Animation/AnimationClip.h"
#include "Gambit/Animation/AnimationControl.h"
#include "Gambit/Animation/Easing.h"
#include "Gambit/Animation/Tween.h"
#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Core/ClosestNames.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/Math.h"
#include "Gambit/Renderer/Components/RenderComponents.h"
#include "Gambit/Renderer/MeshSource.h"
#include "Gambit/Renderer/MeshUtils.h"
#include "Gambit/Renderer/VertexCache.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/MissingMembers.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace Gambit
{
	namespace
	{
		// Work units (CountScriptWork): a call looks up components and assets; joint queries walk the skeleton.
		constexpr uint64_t CallWork = 50;
		constexpr uint64_t JointWork = 500;

		World& RequireAnimation(ScriptEngine& engine, std::string_view function)
		{
			World* world = engine.GetWorld();
			if (world == nullptr || AnimationWorld::Find(*world) == nullptr)
			{
				ThrowScriptError("{}: this world has no animation", function);
			}
			return *world;
		}

		template<typename T>
		T Unwrap(Result<T> result, std::string_view function)
		{
			if (!result)
			{
				ThrowScriptError("{}: {}", function, result.GetError().Message);
			}
			return std::move(*result);
		}

		void Unwrap(const Result<void>& result, std::string_view function)
		{
			if (!result)
			{
				ThrowScriptError("{}: {}", function, result.GetError().Message);
			}
		}

		// What every function on an animator starts with.
		struct Target
		{
			World* Scene = nullptr;
			Entity Self;
		};

		Target
		Resolve(ScriptEngine& engine, const ScriptEntity& entity, std::string_view function, uint64_t work = CallWork)
		{
			CountScriptWork(engine, work);
			World& world = RequireAnimation(engine, function);
			return { &world, ResolveEntity(engine, entity) };
		}

		AnimatorComponent& RequireAnimator(const Target& target, std::string_view function)
		{
			AnimatorComponent* animator = Entity(target.Self).TryGetComponent<AnimatorComponent>();
			if (animator == nullptr)
			{
				ThrowScriptError("{}: '{}' has no Animator", function, target.Self.GetName());
			}
			return *animator;
		}

		bool IsString(const sol::object& value)
		{
			return value.get_type() == sol::type::string;
		}

		// The index of a layer by its name or its number from 1; nil is the first.
		size_t RequireLayerIndex(const Target& target, const sol::object& value, std::string_view function)
		{
			const AnimatorComponent& animator = RequireAnimator(target, function);
			std::optional<size_t> index;
			if (!value.valid())
			{
				index = FindLayer(animator, {});
			}
			else if (IsString(value))
			{
				const std::string_view name = value.as<std::string_view>();
				index = name.empty() ? std::nullopt : FindLayer(animator, name);
			}
			else if (const std::optional<int64_t> number = ToInteger(value);
			         number && *number >= 1 && static_cast<uint64_t>(*number) <= animator.Layers.size())
			{
				index = static_cast<size_t>(*number - 1);
			}
			if (!index)
			{
				std::string known;
				for (const AnimationLayer& layer : animator.Layers)
				{
					known += std::format("{}'{}'", known.empty() ? "" : ", ", layer.Name);
				}
				ThrowScriptError(
					"{}: the animator of '{}' has no such layer (it has {})", function, target.Self.GetName(),
					known.empty() ? "none" : known);
			}
			return *index;
		}

		AnimationLayer& RequireLayer(const Target& target, const sol::object& value, std::string_view function)
		{
			const size_t index = RequireLayerIndex(target, value, function);
			return RequireAnimator(target, function).Layers[index];
		}

		// A clip by its name among Animator.Clips, or by the handle ("0x...") of any clip.
		UUID RequireClip(ScriptEngine& engine, const Target& target, std::string_view name, std::string_view function)
		{
			if (name.starts_with("0x"))
			{
				return RequireAsset<AnimationClip>(engine, name, function)->GetHandle();
			}
			return Unwrap(FindClip(*target.Scene, target.Self, name), function);
		}

		float CheckNumber(double value, std::string_view function, std::string_view name, double min, double max)
		{
			if (!(value >= min && value <= max))
			{
				ThrowScriptError("{}: {} must be a number from {} to {}", function, name, min, max);
			}
			return static_cast<float>(value);
		}

		constexpr double MaxSpeed = 1000.0;
		constexpr double MaxSeconds = 1.0e6;

		sol::table
		RequireOptions(const sol::object& value, std::string_view what, std::initializer_list<std::string_view> known)
		{
			if (value.get_type() != sol::type::table)
			{
				ThrowScriptError("{}: expected a table", what);
			}
			const sol::table table = value.as<sol::table>();
			for (const auto& [key, member] : table)
			{
				const std::string name = key.get_type() == sol::type::string ? key.template as<std::string>() : "?";
				if (std::ranges::find(known, name) != known.end())
				{
					continue;
				}
				std::string list;
				for (const std::string_view expected : known)
				{
					list += std::format("{}{}", list.empty() ? "" : ", ", expected);
				}
				ThrowScriptError("{}: unknown key '{}' (known keys: {})", what, name, list);
			}
			return table;
		}

		void BindCaches(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["PlayCache"] = [engine](const ScriptEntity& entity, std::string_view reference, sol::object options) {
				constexpr std::string_view Function = "Animation.PlayCache";
				const Target target = Resolve(*engine, entity, Function);
				const Ref<VertexCache> cache = RequireAsset<VertexCache>(*engine, reference, Function);
				VertexCacheComponent component;
				component.Cache = cache->GetHandle();
				std::optional<double> time;
				if (options.valid())
				{
					const std::string what = std::format("{}: options", Function);
					const sol::table values = RequireOptions(options, what, { "Loop", "Speed", "Time" });
					component.Loop =
						GetOptionalArgument<bool>(values.raw_get<sol::object>("Loop"), what + ".Loop", "a boolean")
							.value_or(true);
					if (const std::optional<double> speed = GetOptionalArgument<double>(
							values.raw_get<sol::object>("Speed"), what + ".Speed", "a number"))
					{
						component.Speed = CheckNumber(*speed, what, "Speed", -MaxSpeed, MaxSpeed);
					}
					if (const std::optional<double> at = GetOptionalArgument<double>(
							values.raw_get<sol::object>("Time"), what + ".Time", "a number"))
					{
						time = CheckNumber(*at, what, "Time", 0.0, MaxSeconds);
					}
				}
				// Backwards starts at the end, like a clip.
				component.Time = time.value_or(component.Speed < 0.0f ? cache->GetDuration(component.Loop) : 0.0);
				Entity self = target.Self;
				self.AddOrReplaceComponent<VertexCacheComponent>(component);
			};
			table["StopCache"] = [engine](const ScriptEntity& entity) {
				constexpr std::string_view Function = "Animation.StopCache";
				Entity self = Resolve(*engine, entity, Function).Self;
				if (self.HasComponent<VertexCacheComponent>())
				{
					self.RemoveComponent<VertexCacheComponent>();
				}
			};
			table["GetCacheDuration"] = [engine](std::string_view reference, sol::object loop) {
				constexpr std::string_view Function = "Animation.GetCacheDuration";
				const bool loops =
					GetOptionalArgument<bool>(loop, std::format("{}: loop", Function), "a boolean").value_or(true);
				return RequireAsset<VertexCache>(*engine, reference, Function)->GetDuration(loops);
			};
		}

		PlayOptions ReadPlayOptions(const sol::object& value, std::string_view function, bool fade)
		{
			PlayOptions options;
			if (!value.valid())
			{
				return options;
			}
			const std::string what = std::format("{}: options", function);
			const sol::table table = fade ? RequireOptions(value, what, { "Layer", "Fade", "Loop", "Speed" })
										  : RequireOptions(value, what, { "Layer", "Loop", "Speed" });
			options.Layer =
				GetOptionalArgument<std::string>(table.raw_get<sol::object>("Layer"), what + ".Layer", "a layer name")
					.value_or(std::string());
			options.Loop = GetOptionalArgument<bool>(table.raw_get<sol::object>("Loop"), what + ".Loop", "a boolean");
			if (const std::optional<double> speed =
			        GetOptionalArgument<double>(table.raw_get<sol::object>("Speed"), what + ".Speed", "a number"))
			{
				options.Speed = CheckNumber(*speed, what, "Speed", -MaxSpeed, MaxSpeed);
			}
			if (fade)
			{
				options.Fade = CheckNumber(
					GetOptionalArgument<double>(table.raw_get<sol::object>("Fade"), what + ".Fade", "a number")
						.value_or(0.0),
					what, "Fade", 0.0, MaxSeconds);
			}
			return options;
		}

		size_t Play(
			ScriptEngine& engine, const ScriptEntity& entity, std::string_view clip, const PlayOptions& options,
			std::string_view function)
		{
			const Target target = Resolve(engine, entity, function);
			const UUID handle = RequireClip(engine, target, clip, function);
			return Unwrap(PlayClip(*target.Scene, target.Self, handle, options), function) + 1;
		}

		void BindPlayback(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["Play"] = [engine](const ScriptEntity& entity, std::string_view clip, sol::object options) {
				constexpr std::string_view Function = "Animation.Play";
				return Play(*engine, entity, clip, ReadPlayOptions(options, Function, true), Function);
			};
			table["CrossFade"] =
				[engine](const ScriptEntity& entity, std::string_view clip, double duration, sol::object options) {
					constexpr std::string_view Function = "Animation.CrossFade";
					PlayOptions play = ReadPlayOptions(options, Function, false);
					play.Fade = CheckNumber(duration, Function, "duration", 0.0, MaxSeconds);
					return Play(*engine, entity, clip, play, Function);
				};
			table["Stop"] = [engine](const ScriptEntity& entity, sol::object layer, sol::object fade) {
				constexpr std::string_view Function = "Animation.Stop";
				const Target target = Resolve(*engine, entity, Function);
				const float seconds = CheckNumber(
					GetOptionalArgument<double>(fade, std::format("{}: fade", Function), "a number").value_or(0.0),
					Function, "fade", 0.0, MaxSeconds);
				const size_t index = RequireLayerIndex(target, layer, Function);
				Unwrap(StopLayer(*target.Scene, target.Self, index, seconds), Function);
			};
			table["SetLayerWeight"] = [engine](const ScriptEntity& entity, sol::object layer, double weight) {
				constexpr std::string_view Function = "Animation.SetLayerWeight";
				const Target target = Resolve(*engine, entity, Function);
				RequireLayer(target, layer, Function).Weight = CheckNumber(weight, Function, "weight", 0.0, 1.0);
			};
			table["SetSpeed"] = [engine](const ScriptEntity& entity, double speed, sol::object layer) {
				constexpr std::string_view Function = "Animation.SetSpeed";
				const Target target = Resolve(*engine, entity, Function);
				const float value = CheckNumber(speed, Function, "speed", -MaxSpeed, MaxSpeed);
				AnimationLayer& changed = RequireLayer(target, layer, Function);
				changed.Speed = value;
				changed.Fade.Speed = value;
			};
			// A layer that fades to a clip tells and sets the time of that clip: the one last asked for.
			table["GetTime"] = [engine](const ScriptEntity& entity, sol::object layer) {
				constexpr std::string_view Function = "Animation.GetTime";
				const Target target = Resolve(*engine, entity, Function);
				const AnimationLayer& read = RequireLayer(target, layer, Function);
				return read.Fade.Duration > 0.0f && read.Fade.TargetClip.IsValid() ? read.Fade.Time : read.Time;
			};
			table["SetTime"] = [engine](const ScriptEntity& entity, double time, sol::object layer) {
				constexpr std::string_view Function = "Animation.SetTime";
				const Target target = Resolve(*engine, entity, Function);
				if (!(time >= 0.0 && time <= MaxSeconds))
				{
					ThrowScriptError("{}: time must be a number from 0 to {}", Function, MaxSeconds);
				}
				AnimationLayer& changed = RequireLayer(target, layer, Function);
				const bool fading = changed.Fade.Duration > 0.0f && changed.Fade.TargetClip.IsValid();
				(fading ? changed.Fade.Time : changed.Time) = time;
			};
		}

		uint32_t RequireJoint(const Target& target, const sol::object& value, std::string_view function)
		{
			if (IsString(value))
			{
				return Unwrap(FindJoint(*target.Scene, target.Self, value.as<std::string_view>()), function);
			}
			const std::optional<int64_t> number = ToInteger(value);
			const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), function);
			if (!number || *number < 1 || static_cast<uint64_t>(*number) > skeleton->GetJointCount())
			{
				ThrowScriptError(
					"{}: a joint is its name or its number from 1 to {}", function, skeleton->GetJointCount());
			}
			return static_cast<uint32_t>(*number - 1);
		}

		using Pose = std::tuple<ScriptVec3, ScriptQuat, ScriptVec3>;

		Pose Decompose(const glm::mat4& matrix, std::string_view function)
		{
			glm::vec3 translation(0.0f);
			glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
			glm::vec3 scale(1.0f);
			if (!DecomposeTransform(matrix, translation, rotation, scale))
			{
				ThrowScriptError("{}: the joint's transform has no rotation (a zero scale?)", function);
			}
			return { ScriptVec3(translation), ScriptQuat(rotation), ScriptVec3(scale) };
		}

		JointOverride
		ReadOverride(const sol::object& value, std::initializer_list<std::string_view> known, std::string_view function)
		{
			const std::string what = std::format("{}: transform", function);
			const sol::table table = RequireOptions(value, what, known);
			JointOverride change;
			if (const std::optional<ScriptVec3> translation = GetOptionalArgument<ScriptVec3>(
					table.raw_get<sol::object>("Translation"), what + ".Translation", "a Vec3"))
			{
				change.Translation = translation->Get();
			}
			if (const std::optional<ScriptQuat> rotation = GetOptionalArgument<ScriptQuat>(
					table.raw_get<sol::object>("Rotation"), what + ".Rotation", "a Quat"))
			{
				const glm::quat turn = rotation->Get();
				const float length = glm::length(turn);
				if (!std::isfinite(length) || length < 1.0e-3f)
				{
					ThrowScriptError("{}.Rotation: not a rotation", what);
				}
				change.Rotation = turn / length;
			}
			if (const std::optional<ScriptVec3> scale =
			        GetOptionalArgument<ScriptVec3>(table.raw_get<sol::object>("Scale"), what + ".Scale", "a Vec3"))
			{
				change.Scale = scale->Get();
			}
			return change;
		}

		void SetJoint(
			ScriptEngine& engine, const ScriptEntity& entity, const sol::object& joint, const sol::object& transform,
			bool modelSpace, std::string_view function)
		{
			const Target target = Resolve(engine, entity, function, JointWork);
			JointOverride change = ReadOverride(transform, { "Translation", "Rotation", "Scale" }, function);
			change.Joint = RequireJoint(target, joint, function);
			change.ModelSpace = modelSpace;
			Unwrap(OverrideJoint(*target.Scene, target.Self, change), function);
		}

		void OffsetJoint(
			ScriptEngine& engine, const ScriptEntity& entity, const sol::object& joint, const sol::object& offset)
		{
			constexpr std::string_view Function = "Animation.OffsetJoint";
			const Target target = Resolve(engine, entity, Function, JointWork);
			JointOverride change = ReadOverride(offset, { "Translation", "Rotation" }, Function);
			change.Joint = RequireJoint(target, joint, Function);
			change.Offset = true;
			Unwrap(OverrideJoint(*target.Scene, target.Self, change), Function);
		}

		void BindJointFunctions(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["FindJoint"] =
				[engine](const ScriptEntity& entity, std::string_view name, sol::this_state state) -> sol::object {
				constexpr std::string_view Function = "Animation.FindJoint";
				const Target target = Resolve(*engine, entity, Function);
				const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), Function);
				const std::optional<uint32_t> joint = skeleton->FindJoint(name);
				return joint ? sol::make_object(state, *joint + 1) : sol::object(sol::lua_nil);
			};
			table["GetJointLocal"] = [engine](const ScriptEntity& entity, sol::object joint) -> Pose {
				constexpr std::string_view Function = "Animation.GetJointLocal";
				const Target target = Resolve(*engine, entity, Function, JointWork);
				const JointPose pose =
					Unwrap(GetJointLocal(*target.Scene, target.Self, RequireJoint(target, joint, Function)), Function);
				return { ScriptVec3(pose.Translation), ScriptQuat(pose.Rotation), ScriptVec3(pose.Scale) };
			};
			table["GetJointModel"] = [engine](const ScriptEntity& entity, sol::object joint) -> Pose {
				constexpr std::string_view Function = "Animation.GetJointModel";
				const Target target = Resolve(*engine, entity, Function, JointWork);
				return Decompose(
					Unwrap(GetJointModel(*target.Scene, target.Self, RequireJoint(target, joint, Function)), Function),
					Function);
			};
			table["GetJointWorld"] = [engine](const ScriptEntity& entity, sol::object joint) -> Pose {
				constexpr std::string_view Function = "Animation.GetJointWorld";
				const Target target = Resolve(*engine, entity, Function, JointWork);
				const glm::mat4 model =
					Unwrap(GetJointModel(*target.Scene, target.Self, RequireJoint(target, joint, Function)), Function);
				return Decompose(target.Scene->ComputeWorldTransform(target.Self) * model, Function);
			};
			table["SetJointLocal"] = [engine](const ScriptEntity& entity, sol::object joint, sol::object transform) {
				SetJoint(*engine, entity, joint, transform, false, "Animation.SetJointLocal");
			};
			table["SetJointModel"] = [engine](const ScriptEntity& entity, sol::object joint, sol::object transform) {
				SetJoint(*engine, entity, joint, transform, true, "Animation.SetJointModel");
			};
			table["OffsetJoint"] = [engine](const ScriptEntity& entity, sol::object joint, sol::object offset) {
				OffsetJoint(*engine, entity, joint, offset);
			};
		}

		// ---- Morph targets ----

		constexpr double MaxMorphWeight = 1.0e6;

		// The mesh with morph targets that an entity draws.
		Ref<MeshSource> RequireMorphedMesh(const Target& target, std::string_view function)
		{
			AssetManager* assets = AnimationWorld::Find(*target.Scene)->GetAssets();
			const MeshRendererComponent* renderer = Entity(target.Self).TryGetComponent<MeshRendererComponent>();
			Ref<MeshSource> mesh;
			if (assets != nullptr && renderer != nullptr && renderer->Mesh.IsValid()
			    && assets->GetType(renderer->Mesh) == AssetType::Mesh)
			{
				mesh = assets->GetAsset<MeshSource>(renderer->Mesh);
			}
			if (mesh == nullptr || mesh->GetMorphs().empty())
			{
				ThrowScriptError("{}: '{}' draws no mesh with morph targets", function, target.Self.GetName());
			}
			return mesh;
		}

		// The index of a morph target by its name or its number from 1.
		size_t
		RequireMorph(const Target& target, const MeshSource& mesh, const sol::object& value, std::string_view function)
		{
			const std::vector<MorphTarget>& morphs = mesh.GetMorphs();
			if (IsString(value))
			{
				const std::string_view name = value.as<std::string_view>();
				if (const std::optional<uint32_t> found = mesh.FindMorph(name))
				{
					return *found;
				}
				std::vector<std::string> names;
				for (const MorphTarget& morph : morphs)
				{
					names.push_back(morph.Name);
				}
				const std::vector<std::string> close = FindClosestNames(name, names, 1);
				ThrowScriptError(
					"{}: the mesh of '{}' has no morph target '{}'{}", function, target.Self.GetName(),
					Bindings::ShortenKey(name),
					close.empty() ? std::string() : std::format(" (did you mean '{}'?)", close.front()));
			}
			const std::optional<int64_t> number = ToInteger(value);
			if (!number || *number < 1 || static_cast<uint64_t>(*number) > morphs.size())
			{
				ThrowScriptError(
					"{}: a morph target of '{}' is a name or a number from 1 to {}", function, target.Self.GetName(),
					morphs.size());
			}
			return static_cast<size_t>(*number - 1);
		}

		std::vector<float> ReadMorphWeights(const Target& target, const MeshSource& mesh)
		{
			const MorphWeightsComponent* component = Entity(target.Self).TryGetComponent<MorphWeightsComponent>();
			return MeshUtils::ResolveMorphWeights(
				mesh.GetData().MorphWeights,
				component != nullptr ? std::span<const float>(component->Weights) : std::span<const float>());
		}

		void BindMorphs(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["GetMorphWeight"] = [engine](const ScriptEntity& entity, sol::object morph) -> float {
				constexpr std::string_view Function = "Animation.GetMorphWeight";
				const Target target = Resolve(*engine, entity, Function);
				const Ref<MeshSource> mesh = RequireMorphedMesh(target, Function);
				const size_t index = RequireMorph(target, *mesh, morph, Function);
				return ReadMorphWeights(target, *mesh)[index];
			};
			table["GetMorphWeights"] = [engine](const ScriptEntity& entity, sol::this_state state) -> sol::table {
				constexpr std::string_view Function = "Animation.GetMorphWeights";
				const Target target = Resolve(*engine, entity, Function);
				const Ref<MeshSource> mesh = RequireMorphedMesh(target, Function);
				CountScriptWork(*engine, mesh->GetMorphs().size());
				const std::vector<float> weights = ReadMorphWeights(target, *mesh);
				sol::state_view lua(state);
				sol::table result = lua.create_table(0, static_cast<int>(weights.size()));
				for (size_t index = 0; index < weights.size(); ++index)
				{
					result.raw_set(mesh->GetMorphs()[index].Name, weights[index]);
				}
				result.push(lua.lua_state());
				Bindings::GuardOwnKeys(lua.lua_state(), -1, "MorphWeights");
				lua_pop(lua.lua_state(), 1);
				return result;
			};
			table["SetMorphWeight"] = [engine](const ScriptEntity& entity, sol::object morph, double weight) {
				constexpr std::string_view Function = "Animation.SetMorphWeight";
				const Target target = Resolve(*engine, entity, Function);
				const Ref<MeshSource> mesh = RequireMorphedMesh(target, Function);
				const size_t index = RequireMorph(target, *mesh, morph, Function);
				const float value = CheckNumber(weight, Function, "the weight", -MaxMorphWeight, MaxMorphWeight);
				std::vector<float> weights = ReadMorphWeights(target, *mesh);
				weights[index] = value;
				Entity self = target.Self;
				if (MorphWeightsComponent* component = self.TryGetComponent<MorphWeightsComponent>())
				{
					component->Weights = std::move(weights);
				}
				else
				{
					self.AddComponent<MorphWeightsComponent>(std::move(weights));
				}
			};
		}

		// ---- Inverse kinematics ----

		double RequireNumber(
			const sol::table& table, const char* key, double fallback, double min, double max, std::string_view what)
		{
			const double value = GetOptionalArgument<double>(
									 table.raw_get<sol::object>(key), std::format("{}.{}", what, key), "a number")
									 .value_or(fallback);
			static_cast<void>(CheckNumber(value, what, key, min, max));
			return value;
		}

		std::optional<glm::vec3> ReadVector(const sol::table& table, const char* key, std::string_view what)
		{
			const std::optional<ScriptVec3> value = GetOptionalArgument<ScriptVec3>(
				table.raw_get<sol::object>(key), std::format("{}.{}", what, key), "a Vec3");
			if (!value)
			{
				return std::nullopt;
			}
			const glm::vec3 vector = value->Get();
			if (!std::isfinite(vector.x + vector.y + vector.z))
			{
				ThrowScriptError("{}.{} must be finite", what, key);
			}
			return vector;
		}

		// A goal given as a place in the world (Vec3) or an entity to follow.
		IKTarget ReadPlace(ScriptEngine& engine, const sol::object& value, std::string_view what)
		{
			IKTarget target;
			if (value.is<ScriptEntity>())
			{
				target.Entity = ResolveEntity(engine, value.as<const ScriptEntity&>()).GetUUID();
				return target;
			}
			if (value.is<ScriptVec3>())
			{
				target.Position = value.as<const ScriptVec3&>().Get();
				if (std::isfinite(target.Position.x + target.Position.y + target.Position.z))
				{
					return target;
				}
				ThrowScriptError("{} must be finite", what);
			}
			ThrowScriptError("{}: expected a Vec3 or an Entity, got {}", what, GetLuaTypeName(value));
		}

		// Applies Target, Offset and Rotation of the options to a goal; `required` for one that has none yet. A goal
		// `fromPose` takes an Offset without a Target (D-146).
		void ReadTarget(
			ScriptEngine& engine, const sol::table& table, IKTarget& target, bool required, std::string_view what,
			bool fromPose = false)
		{
			const sol::object place = table.raw_get<sol::object>("Target");
			if (place.valid())
			{
				target = ReadPlace(engine, place, std::format("{}.Target", what));
			}
			else if (required)
			{
				ThrowScriptError("{}: the goal needs a Target (a Vec3 or an Entity)", what);
			}
			if (const std::optional<glm::vec3> offset = ReadVector(table, "Offset", what))
			{
				if (!target.Entity.IsValid() && !fromPose)
				{
					ThrowScriptError("{}.Offset is for a Target that is an Entity", what);
				}
				target.Position = *offset;
			}
			if (const std::optional<ScriptQuat> rotation = GetOptionalArgument<ScriptQuat>(
					table.raw_get<sol::object>("Rotation"), std::format("{}.Rotation", what), "a Quat"))
			{
				const glm::quat turn = rotation->Get();
				const float length = glm::length(turn);
				if (!std::isfinite(length) || length < 1.0e-3f)
				{
					ThrowScriptError("{}.Rotation: not a rotation", what);
				}
				target.Rotation = turn / length;
			}
		}

		sol::table ReadIKOptions(
			ScriptEngine& engine, const sol::object& value, std::initializer_list<std::string_view> known,
			std::string_view what)
		{
			if (!value.valid())
			{
				return sol::state_view(value.lua_state() != nullptr ? value.lua_state() : engine.GetLuaState())
					.create_table();
			}
			return RequireOptions(value, what, known);
		}

		std::string JointName(const Target& target, const sol::object& value, std::string_view function)
		{
			const uint32_t joint = RequireJoint(target, value, function);
			const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), function);
			return skeleton->GetJoints()[joint].Name;
		}

		// The entity's component, added when it has none: only once everything about the call is known to be right.
		template<typename Component>
		Component& Require(Entity entity)
		{
			Component* component = entity.TryGetComponent<Component>();
			return component != nullptr ? *component : entity.AddComponent<Component>();
		}

		// The first element the predicate names, or a new one; `index` is its place.
		template<typename Component, typename Element, typename Match>
		Element Find(Entity entity, std::vector<Element> Component::*list, const Match& match, size_t& index)
		{
			if (const Component* component = entity.TryGetComponent<Component>())
			{
				const std::vector<Element>& elements = component->*list;
				const auto found = std::ranges::find_if(elements, match);
				index = static_cast<size_t>(found - elements.begin());
				if (found != elements.end())
				{
					return *found;
				}
				return Element();
			}
			index = 0;
			return Element();
		}

		template<typename Component, typename Element>
		size_t Store(Entity entity, std::vector<Element> Component::*list, size_t index, Element element)
		{
			std::vector<Element>& elements = Require<Component>(entity).*list;
			if (index < elements.size())
			{
				elements[index] = std::move(element);
			}
			else
			{
				elements.push_back(std::move(element));
				index = elements.size() - 1;
			}
			return index + 1;
		}

		size_t SetTwoBoneIK(
			ScriptEngine& engine, const ScriptEntity& entity, const sol::object& joint, const sol::object& options)
		{
			constexpr std::string_view Function = "Animation.SetTwoBoneIK";
			const Target target = Resolve(engine, entity, Function, JointWork);
			const std::string what = std::format("{}: options", Function);
			const std::string end = JointName(target, joint, Function);
			const sol::table table = ReadIKOptions(
				engine, options,
				{ "Target", "FromPose", "Offset", "Rotation", "Pole", "Mid", "Root", "Weight", "RotationWeight",
			      "Softness" },
				what);
			size_t index = 0;
			IKLimb limb = Find(
				target.Self, &TwoBoneIKComponent::Limbs, [&](const IKLimb& each) { return each.End == end; }, index);
			const bool added = limb.End.empty();
			limb.End = end;
			const std::optional<bool> fromPose =
				GetOptionalArgument<bool>(table.raw_get<sol::object>("FromPose"), what + ".FromPose", "a boolean");
			const bool placed = table.raw_get<sol::object>("Target").valid();
			if (fromPose.value_or(false) && placed)
			{
				ThrowScriptError("{}: FromPose is given in place of a Target, not with one", what);
			}
			// A limb goes from one kind of target to the other by naming the new one.
			const bool changes = fromPose.value_or(false) ? !limb.FromPose : limb.FromPose && (placed || fromPose);
			if (changes)
			{
				limb.FromPose = !limb.FromPose;
				limb.Target = IKTarget();
			}
			ReadTarget(engine, table, limb.Target, (added || changes) && !limb.FromPose, what, limb.FromPose);
			if (const sol::object pole = table.raw_get<sol::object>("Pole"); pole.valid())
			{
				if (pole.is<bool>() && !pole.as<bool>())
				{
					limb.UsePole = false;
				}
				else
				{
					limb.Pole = ReadPlace(engine, pole, what + ".Pole");
					limb.UsePole = true;
				}
			}
			if (const sol::object mid = table.raw_get<sol::object>("Mid"); mid.valid())
			{
				limb.Mid = JointName(target, mid, Function);
			}
			if (const sol::object root = table.raw_get<sol::object>("Root"); root.valid())
			{
				limb.Root = JointName(target, root, Function);
			}
			limb.Weight = static_cast<float>(RequireNumber(table, "Weight", limb.Weight, 0.0, 1.0, what));
			limb.RotationWeight =
				static_cast<float>(RequireNumber(table, "RotationWeight", limb.RotationWeight, 0.0, 1.0, what));
			limb.Softness = static_cast<float>(RequireNumber(table, "Softness", limb.Softness, 0.0, 1.0, what));

			// The joints above must be there, in this order.
			const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), Function);
			const auto above = [&](std::string_view name, uint32_t below) {
				int32_t at = skeleton->GetJoints()[below].Parent;
				if (!name.empty())
				{
					const std::optional<uint32_t> wanted = skeleton->FindJoint(name);
					while (at >= 0 && (!wanted || static_cast<uint32_t>(at) != *wanted))
					{
						at = skeleton->GetJoints()[at].Parent;
					}
				}
				if (at < 0)
				{
					ThrowScriptError(
						"{}: there is no joint {}above '{}'", Function,
						name.empty() ? std::string() : std::format("'{}' ", name), skeleton->GetJoints()[below].Name);
				}
				return static_cast<uint32_t>(at);
			};
			static_cast<void>(above(limb.Root, above(limb.Mid, *skeleton->FindJoint(end))));
			return Store(target.Self, &TwoBoneIKComponent::Limbs, index, std::move(limb));
		}

		// Whether `ancestor` is a joint above `joint`.
		bool IsAbove(const Skeleton& skeleton, uint32_t ancestor, uint32_t joint)
		{
			for (int32_t at = skeleton.GetJoints()[joint].Parent; at >= 0; at = skeleton.GetJoints()[at].Parent)
			{
				if (static_cast<uint32_t>(at) == ancestor)
				{
					return true;
				}
			}
			return false;
		}

		std::vector<IKChainLimit> ReadLimits(const Target& target, const sol::object& value, std::string_view function)
		{
			const std::string what = std::format("{}: options.Limits", function);
			if (value.get_type() != sol::type::table)
			{
				ThrowScriptError("{}: expected a table of joint names", what);
			}
			const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), function);
			std::map<uint32_t, IKChainLimit> limits; // by joint: the order of a Lua table is none
			for (const auto& [key, member] : value.as<sol::table>())
			{
				const uint32_t joint = RequireJoint(target, key.template as<sol::object>(), function);
				const sol::table table = RequireOptions(member, what, { "Cone", "Axis", "Min", "Max" });
				IKChainLimit limit;
				limit.Joint = skeleton->GetJoints()[joint].Name;
				limit.ConeAngle = static_cast<float>(RequireNumber(table, "Cone", 180.0, 0.0, 180.0, what));
				limit.HingeAxis = ReadVector(table, "Axis", what).value_or(glm::vec3(0.0f));
				limit.MinAngle = static_cast<float>(RequireNumber(table, "Min", -180.0, -180.0, 180.0, what));
				limit.MaxAngle = static_cast<float>(RequireNumber(table, "Max", 180.0, -180.0, 180.0, what));
				limits[joint] = std::move(limit);
			}
			std::vector<IKChainLimit> result;
			for (auto& [joint, limit] : limits)
			{
				result.push_back(std::move(limit));
			}
			return result;
		}

		size_t SetChainIK(
			ScriptEngine& engine, const ScriptEntity& entity, const sol::object& joint, const sol::object& options)
		{
			constexpr std::string_view Function = "Animation.SetChainIK";
			const Target target = Resolve(engine, entity, Function, JointWork);
			const std::string what = std::format("{}: options", Function);
			const std::string tip = JointName(target, joint, Function);
			const sol::table table = ReadIKOptions(
				engine, options,
				{ "Root", "Target", "Offset", "Rotation", "Weight", "Iterations", "Tolerance", "Limits" }, what);
			size_t index = 0;
			IKChainGoal chain = Find(
				target.Self, &ChainIKComponent::Chains, [&](const IKChainGoal& each) { return each.Tip == tip; },
				index);
			const bool added = chain.Tip.empty();
			chain.Tip = tip;
			if (const sol::object root = table.raw_get<sol::object>("Root"); root.valid())
			{
				chain.Root = JointName(target, root, Function);
			}
			else if (added)
			{
				ThrowScriptError("{}: a new chain needs a Root (the joint it starts at)", what);
			}
			ReadTarget(engine, table, chain.Target, added, what);
			chain.Weight = static_cast<float>(RequireNumber(table, "Weight", chain.Weight, 0.0, 1.0, what));
			const double iterations = RequireNumber(table, "Iterations", chain.Iterations, 0.0, 100.0, what);
			chain.Iterations = static_cast<int32_t>(iterations);
			chain.Tolerance = static_cast<float>(RequireNumber(table, "Tolerance", chain.Tolerance, 0.0, 1.0e6, what));
			if (const sol::object limits = table.raw_get<sol::object>("Limits"); limits.valid())
			{
				chain.Limits = ReadLimits(target, limits, Function);
			}
			const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), Function);
			const std::optional<uint32_t> root = skeleton->FindJoint(chain.Root);
			const uint32_t end = *skeleton->FindJoint(tip);
			if (!root || !IsAbove(*skeleton, *root, end))
			{
				ThrowScriptError("{}: '{}' is no joint above '{}'", Function, chain.Root, tip);
			}
			for (const IKChainLimit& limit : chain.Limits)
			{
				const std::optional<uint32_t> limited = skeleton->FindJoint(limit.Joint);
				if (!limited || !IsAbove(*skeleton, *limited, end)
				    || (*limited != *root && !IsAbove(*skeleton, *root, *limited)))
				{
					ThrowScriptError("{}: the chain does not turn the limited joint '{}'", Function, limit.Joint);
				}
			}
			return Store(target.Self, &ChainIKComponent::Chains, index, std::move(chain));
		}

		// The joint of an aim that looks: the one furthest down (parents come before children).
		std::string LookingJoint(const Skeleton& skeleton, const LookAtAim& aim)
		{
			std::optional<uint32_t> last;
			for (const LookAtJoint& each : aim.Joints)
			{
				if (const std::optional<uint32_t> joint = skeleton.FindJoint(each.Joint))
				{
					last = std::max(last.value_or(0), *joint);
				}
			}
			return last ? skeleton.GetJoints()[*last].Name : std::string();
		}

		size_t SetLookAt(
			ScriptEngine& engine, const ScriptEntity& entity, const sol::object& joint, const sol::object& options)
		{
			constexpr std::string_view Function = "Animation.SetLookAt";
			const Target target = Resolve(engine, entity, Function, JointWork);
			const std::string what = std::format("{}: options", Function);
			const std::string tip = JointName(target, joint, Function);
			const sol::table table = ReadIKOptions(
				engine, options, { "Target", "Offset", "Share", "Shares", "Forward", "Up", "MaxAngle", "Weight" },
				what);
			const Ref<Skeleton> skeleton = Unwrap(FindSkeleton(*target.Scene, target.Self), Function);
			const uint32_t end = *skeleton->FindJoint(tip);
			size_t index = 0;
			LookAtAim aim = Find(
				target.Self, &LookAtComponent::Aims,
				[&](const LookAtAim& each) { return LookingJoint(*skeleton, each) == tip; }, index);
			const bool added = aim.Joints.empty();
			float share = 1.0f;
			for (const LookAtJoint& each : aim.Joints)
			{
				share = each.Joint == tip ? each.Share : share;
			}
			share = static_cast<float>(RequireNumber(table, "Share", share, 0.0, 1000.0, what));
			std::map<uint32_t, float> shares; // by joint: root first, as the skeleton orders them
			const sol::object others = table.raw_get<sol::object>("Shares");
			if (others.valid())
			{
				if (others.get_type() != sol::type::table)
				{
					ThrowScriptError("{}.Shares: expected a table of joint names and shares", what);
				}
				for (const auto& [key, value] : others.as<sol::table>())
				{
					const uint32_t other = RequireJoint(target, key.template as<sol::object>(), Function);
					if (!IsAbove(*skeleton, other, end))
					{
						ThrowScriptError(
							"{}.Shares: '{}' is no joint above '{}'", what, skeleton->GetJoints()[other].Name, tip);
					}
					const std::optional<double> number =
						GetOptionalArgument<double>(value.template as<sol::object>(), what + ".Shares", "a number");
					shares[other] = CheckNumber(number.value_or(0.0), what, "Shares", 0.0, 1000.0);
				}
			}
			else
			{
				for (const LookAtJoint& each : aim.Joints)
				{
					if (const std::optional<uint32_t> other = skeleton->FindJoint(each.Joint); other && *other != end)
					{
						shares[*other] = each.Share;
					}
				}
			}
			shares[end] = share;
			aim.Joints.clear();
			for (const auto& [each, part] : shares)
			{
				aim.Joints.push_back({ skeleton->GetJoints()[each].Name, part });
			}
			ReadTarget(engine, table, aim.Target, added, what);
			if (const std::optional<glm::vec3> forward = ReadVector(table, "Forward", what))
			{
				aim.Forward = *forward;
			}
			if (const std::optional<glm::vec3> up = ReadVector(table, "Up", what))
			{
				aim.Up = *up;
			}
			if (aim.Forward == glm::vec3(0.0f) || aim.Up == glm::vec3(0.0f))
			{
				ThrowScriptError("{}: Forward and Up must be directions", what);
			}
			aim.MaxAngle = static_cast<float>(RequireNumber(table, "MaxAngle", aim.MaxAngle, 0.0, 180.0, what));
			aim.Weight = static_cast<float>(RequireNumber(table, "Weight", aim.Weight, 0.0, 1.0, what));
			return Store(target.Self, &LookAtComponent::Aims, index, std::move(aim));
		}

		size_t RemoveIK(ScriptEngine& engine, const ScriptEntity& entity, const sol::object& joint)
		{
			constexpr std::string_view Function = "Animation.RemoveIK";
			const Target target = Resolve(engine, entity, Function, JointWork);
			const std::optional<std::string> name =
				joint.valid() ? std::optional(JointName(target, joint, Function)) : std::nullopt;
			const Ref<Skeleton> skeleton = name ? Unwrap(FindSkeleton(*target.Scene, target.Self), Function) : nullptr;
			Entity self = target.Self;
			size_t removed = 0;
			// Takes the elements out, and the component with its last one.
			const auto remove =
				[&]<typename Component, typename Element>(std::vector<Element> Component::*list, const auto& matches) {
					if (Component* component = self.TryGetComponent<Component>())
					{
						removed += std::erase_if(
							component->*list, [&](const Element& element) { return !name || matches(element); });
						if ((component->*list).empty())
						{
							self.RemoveComponent<Component>();
						}
					}
				};
			remove(&LookAtComponent::Aims, [&](const LookAtAim& aim) { return LookingJoint(*skeleton, aim) == *name; });
			remove(&ChainIKComponent::Chains, [&](const IKChainGoal& chain) { return chain.Tip == *name; });
			remove(&TwoBoneIKComponent::Limbs, [&](const IKLimb& limb) { return limb.End == *name; });
			return removed;
		}

		void BindIK(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["SetTwoBoneIK"] = [engine](const ScriptEntity& entity, sol::object joint, sol::object options) {
				return SetTwoBoneIK(*engine, entity, joint, options);
			};
			table["SetChainIK"] = [engine](const ScriptEntity& entity, sol::object joint, sol::object options) {
				return SetChainIK(*engine, entity, joint, options);
			};
			table["SetLookAt"] = [engine](const ScriptEntity& entity, sol::object joint, sol::object options) {
				return SetLookAt(*engine, entity, joint, options);
			};
			table["RemoveIK"] = [engine](const ScriptEntity& entity, sol::object joint) {
				return RemoveIK(*engine, entity, joint);
			};
		}

		// The numbers of a tween's value: a number, a vector, a color or a rotation.
		std::vector<double> ReadNumbers(const sol::object& value, uint32_t width, std::string_view what)
		{
			const auto components = [](const auto& vector, int count) {
				std::vector<double> numbers;
				for (int i = 0; i < count; ++i)
				{
					numbers.push_back(vector[i]);
				}
				return numbers;
			};
			std::vector<double> numbers;
			if (value.get_type() == sol::type::number)
			{
				numbers = { value.as<double>() };
			}
			else if (value.is<ScriptVec2>())
			{
				numbers = components(value.as<const ScriptVec2&>().Get(), 2);
			}
			else if (value.is<ScriptVec3>())
			{
				numbers = components(value.as<const ScriptVec3&>().Get(), 3);
			}
			else if (value.is<ScriptVec4>())
			{
				numbers = components(value.as<const ScriptVec4&>().Get(), 4);
			}
			else if (value.is<ScriptColor>())
			{
				// A Color3 field takes a color without its alpha.
				numbers = components(value.as<const ScriptColor&>().Get(), width == 3 ? 3 : 4);
			}
			else if (value.is<ScriptQuat>())
			{
				const glm::quat turn = value.as<const ScriptQuat&>().Get();
				numbers = { turn.x, turn.y, turn.z, turn.w };
			}
			if (numbers.size() != width)
			{
				ThrowScriptError("{}: the field takes a value of {} numbers", what, width);
			}
			return numbers;
		}

		TweenEasing ReadEasing(const sol::object& value, std::string_view function)
		{
			const std::optional<TweenEasing> easing =
				IsString(value) ? ParseTweenEasing(value.as<std::string_view>()) : std::nullopt;
			if (!easing)
			{
				std::string known;
				for (const TweenEasing each : GetTweenEasings())
				{
					known += std::format("{}{}", known.empty() ? "" : ", ", ToString(each));
				}
				ThrowScriptError("{}: unknown easing (known: {})", function, known);
			}
			return *easing;
		}

		void Tween(
			ScriptEngine& engine, const ScriptEntity& entity, std::string_view field, const sol::object& to,
			double duration, const sol::object& options)
		{
			constexpr std::string_view Function = "Animation.Tween";
			const Target target = Resolve(engine, entity, Function);
			const TweenTarget found = Unwrap(FindTweenTarget(target.Self, field), Function);
			TweenTrack track;
			track.Field = field;
			track.To = ReadNumbers(to, found.Width, std::format("{}: to", Function));
			track.Duration = CheckNumber(duration, Function, "duration", 0.0, MaxSeconds);
			if (IsString(options))
			{
				track.Easing = ReadEasing(options, Function);
			}
			else if (options.valid())
			{
				const std::string what = std::format("{}: options", Function);
				const sol::table table = RequireOptions(options, what, { "Easing", "From", "Delay", "Mode" });
				if (const sol::object easing = table.raw_get<sol::object>("Easing"); easing.valid())
				{
					track.Easing = ReadEasing(easing, Function);
				}
				if (const sol::object from = table.raw_get<sol::object>("From"); from.valid())
				{
					track.From = ReadNumbers(from, found.Width, what + ".From");
				}
				track.Delay = CheckNumber(
					GetOptionalArgument<double>(table.raw_get<sol::object>("Delay"), what + ".Delay", "a number")
						.value_or(0.0),
					what, "Delay", 0.0, MaxSeconds);
				const std::string mode =
					GetOptionalArgument<std::string>(table.raw_get<sol::object>("Mode"), what + ".Mode", "a string")
						.value_or("Once");
				if (mode != "Once" && mode != "Loop" && mode != "PingPong")
				{
					ThrowScriptError("{}.Mode must be \"Once\", \"Loop\" or \"PingPong\"", what);
				}
				track.Mode = mode == "Once" ? TweenMode::Once : mode == "Loop" ? TweenMode::Loop : TweenMode::PingPong;
			}
			Unwrap(AddTween(target.Self, std::move(track)), Function);
		}

		void BindTweens(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["Tween"] = [engine](
								 const ScriptEntity& entity, std::string_view field, sol::object to, double duration,
								 sol::object options) { Tween(*engine, entity, field, to, duration, options); };
			table["StopTween"] = [engine](const ScriptEntity& entity, sol::object field) {
				constexpr std::string_view Function = "Animation.StopTween";
				const Target target = Resolve(*engine, entity, Function);
				const std::optional<std::string> name =
					GetOptionalArgument<std::string>(field, std::format("{}: field", Function), "a field path");
				TweenComponent* tween = Entity(target.Self).TryGetComponent<TweenComponent>();
				return tween == nullptr ? size_t{ 0 } : std::erase_if(tween->Tracks, [&](const TweenTrack& track) {
					return !name || track.Field == *name;
				});
			};
		}

		void BindAnimation(ScriptBindingContext& context)
		{
			sol::table table = context.GetLua().create_table();
			context.GetGlobals()["Animation"] = table;
			BindPlayback(context, table);
			BindJointFunctions(context, table);
			BindIK(context, table);
			BindMorphs(context, table);
			BindCaches(context, table);
			BindTweens(context, table);
		}

		void DocumentAnimation(ApiRegistry& registry)
		{
			const auto function = [&](std::string_view name, std::string_view signature, std::string_view description,
			                          std::string_view example) {
				registry.Document(name, ApiEntryKind::Function, signature, description, example);
			};
			registry.Document(
				"Animation", ApiEntryKind::Table, "Animation",
				"Clips, layers and joints of animators, and tweens (docs/guides/Animation.md). Markers of clips are "
				"world events: world:Events(\"AnimationEvent\"); a tween that arrived: "
				"world:Events(\"TweenFinished\"). "
				"A layer is its name or its number from 1 (nil: the first), a joint its name or its number from 1.",
				"Animation.Play(self, \"walk\")");
			function(
				"Animation.Play",
				"Animation.Play(entity: Entity, clip: string, options?: { Layer?: string, Fade?: number, Loop?: "
				"boolean, Speed?: number }) -> integer",
				"Starts a clip (its name in Animator.Clips, or its handle) from the beginning, with a negative Speed "
				"from the end, on a layer of the Animator, over a crossfade of Fade seconds. A layer name that no "
				"layer "
				"has makes a new layer. Returns the layer's number.",
				"Animation.Play(hero, \"wave\", { Layer = \"Arms\", Loop = false })");
			function(
				"Animation.CrossFade",
				"Animation.CrossFade(entity: Entity, clip: string, duration: number, options?: { Layer?: string, "
				"Loop?: boolean, Speed?: number }) -> integer",
				"Fades a layer to a clip over `duration` seconds. A clip the layer already plays (or fades to) goes "
				"on.",
				"Animation.CrossFade(hero, \"walk\", 0.2)");
			function(
				"Animation.Stop", "Animation.Stop(entity: Entity, layer?: string|integer, fade?: number)",
				"Stops a layer, at once or fading out over `fade` seconds. What only this layer moved goes back: "
				"joints "
				"to the rest pose, entities to where they were.",
				"Animation.Stop(hero, \"Arms\", 0.3)");
			function(
				"Animation.SetLayerWeight",
				"Animation.SetLayerWeight(entity: Entity, layer: string|integer, weight: number)",
				"How much a layer counts, from 0 to 1. A layer of weight 0 fires no events.",
				"Animation.SetLayerWeight(hero, \"Arms\", 0.5)");
			function(
				"Animation.SetSpeed", "Animation.SetSpeed(entity: Entity, speed: number, layer?: string|integer)",
				"How fast a layer plays; negative plays backwards, 0 holds.", "Animation.SetSpeed(hero, 1.5)");
			function(
				"Animation.GetTime", "Animation.GetTime(entity: Entity, layer?: string|integer) -> number",
				"Seconds within the clip the layer plays (or fades to).", "local time = Animation.GetTime(hero)");
			function(
				"Animation.SetTime", "Animation.SetTime(entity: Entity, time: number, layer?: string|integer)",
				"Jumps to a time of the clip the layer plays (or fades to); no events fire for what is jumped over.",
				"Animation.SetTime(hero, 0.5)");
			function(
				"Animation.FindJoint", "Animation.FindJoint(entity: Entity, name: string) -> integer?",
				"The number of a joint of the Animator's skeleton, or nil.",
				"local hand = Animation.FindJoint(hero, \"Hand.R\")");
			function(
				"Animation.GetJointLocal",
				"Animation.GetJointLocal(entity: Entity, joint: string|integer) -> Vec3, Quat, Vec3",
				"Translation, rotation and scale of a joint relative to its parent joint, as of the last animation "
				"update.",
				"local position, rotation = Animation.GetJointLocal(hero, \"Head\")");
			function(
				"Animation.GetJointModel",
				"Animation.GetJointModel(entity: Entity, joint: string|integer) -> Vec3, Quat, Vec3",
				"Translation, rotation and scale of a joint relative to the animator's entity.",
				"local position = Animation.GetJointModel(hero, \"Hand.R\")");
			function(
				"Animation.GetJointWorld",
				"Animation.GetJointWorld(entity: Entity, joint: string|integer) -> Vec3, Quat, Vec3",
				"Translation, rotation and scale of a joint in the world.",
				"local hand = Animation.GetJointWorld(hero, \"Hand.R\")");
			function(
				"Animation.GetMorphWeight",
				"Animation.GetMorphWeight(entity: Entity, target: string|integer) -> number",
				"How far a morph target of the entity's mesh is applied: its MorphWeights, or the mesh's default. A "
				"target is its name or its number from 1.",
				"local smile = Animation.GetMorphWeight(head, \"Smile\")");
			function(
				"Animation.GetMorphWeights", "Animation.GetMorphWeights(entity: Entity) -> { [string]: number }",
				"The weight of every morph target of the entity's mesh by its name. Reading a name the mesh does not "
				"have is an error.",
				"local weights = Animation.GetMorphWeights(head)");
			function(
				"Animation.SetMorphWeight",
				"Animation.SetMorphWeight(entity: Entity, target: string|integer, weight: number)",
				"Sets the weight of one morph target; 1 applies it fully, more and less than that works. A clip that "
				"animates the weights writes over it while it plays.",
				"Animation.SetMorphWeight(head, \"Smile\", 0.5)");
			function(
				"Animation.PlayCache",
				"Animation.PlayCache(entity: Entity, cache: string, options?: { Loop?: boolean, Speed?: number, Time?: "
				"number })",
				"Plays a vertex cache (its path or handle) on the entity's mesh: adds or replaces its VertexCache "
				"component, whose Time, Speed, Loop and Playing may be changed afterwards. With a negative Speed it "
				"starts at the end.",
				"Animation.PlayCache(flag, \"Assets/Cloth/Flag.gvcache\")");
			function(
				"Animation.StopCache", "Animation.StopCache(entity: Entity)",
				"Removes the entity's VertexCache: its mesh has its own shape again. To hold a frame, set Playing to "
				"false instead.",
				"Animation.StopCache(flag)");
			function(
				"Animation.GetCacheDuration", "Animation.GetCacheDuration(cache: string, loop?: boolean) -> number",
				"Seconds from the first frame of a vertex cache to its end; looped (the default) that includes the way "
				"from the last frame back to the first.",
				"local seconds = Animation.GetCacheDuration(\"Assets/Cloth/Flag.gvcache\")");
			function(
				"Animation.SetJointLocal",
				"Animation.SetJointLocal(entity: Entity, joint: string|integer, transform: { Translation?: Vec3, "
				"Rotation?: Quat, Scale?: Vec3 })",
				"Overrides a joint, relative to its parent joint, for one tick: call it every tick to hold it.",
				"Animation.SetJointLocal(hero, \"Head\", { Rotation = Quat.Euler(0, Math.Radians(30), 0) })");
			function(
				"Animation.SetJointModel",
				"Animation.SetJointModel(entity: Entity, joint: string|integer, transform: { Translation?: Vec3, "
				"Rotation?: Quat, Scale?: Vec3 })",
				"Like SetJointLocal, relative to the animator's entity.",
				"Animation.SetJointModel(hero, \"Hand.R\", { Translation = Vec3(0, 1, 0.5) })");
			function(
				"Animation.OffsetJoint",
				"Animation.OffsetJoint(entity: Entity, joint: string|integer, offset: { Translation?: Vec3, Rotation?: "
				"Quat })",
				"Moves and turns a joint on top of its pose for one tick, in the space of the animator's entity: call "
				"it every tick to hold it. Offsets add up, and apply after SetJointLocal and SetJointModel and before "
				"IK.",
				"Animation.OffsetJoint(hero, \"Hips\", { Translation = Vec3(0, -0.1, 0) })");
			function(
				"Animation.SetTwoBoneIK",
				"Animation.SetTwoBoneIK(entity: Entity, joint: string|integer, options?: { Target?: Vec3|Entity, "
				"FromPose?: boolean, Offset?: Vec3, Rotation?: Quat, Pole?: Vec3|Entity|boolean, Mid?: string|integer, "
				"Root?: string|integer, Weight?: number, RotationWeight?: number, Softness?: number }) -> integer",
				"Bends the two bones above `joint` (a hand, a foot) so that it is at Target: a place in the world, or "
				"an entity to follow, Offset in its space. With FromPose the target is where the pose has the joint "
				"before OffsetJoint and IK, moved by Offset along the axes of the world and turned by Rotation. Adds "
				"or changes the element of the TwoBoneIK component for that joint (a new one needs a Target or "
				"FromPose) and returns its number; what the options do not name stays. The knee or elbow bends "
				"towards Pole (false: as the pose bends it). RotationWeight turns the joint to the target's rotation.",
				"Animation.SetTwoBoneIK(hero, \"Foot.L\", { Target = Vec3(0.2, 0.3, 0.5), RotationWeight = 1 })");
			function(
				"Animation.SetChainIK",
				"Animation.SetChainIK(entity: Entity, joint: string|integer, options?: { Root?: string|integer, "
				"Target?: Vec3|Entity, Offset?: Vec3, Rotation?: Quat, Weight?: number, Iterations?: number, "
				"Tolerance?: number, Limits?: table }) -> integer",
				"Bends the joints from Root to `joint` until `joint` is at Target (FABRIK). Limits maps joint names to "
				"{ Cone = degrees } or { Axis = Vec3, Min = degrees, Max = degrees } (a hinge). Adds or changes the "
				"element of the ChainIK component for that joint and returns its number.",
				"Animation.SetChainIK(hero, \"Hand.R\", { Root = \"Chest\", Target = Vec3(0, 1, 1) })");
			function(
				"Animation.SetLookAt",
				"Animation.SetLookAt(entity: Entity, joint: string|integer, options?: { Target?: Vec3|Entity, "
				"Offset?: Vec3, Share?: number, Shares?: table, Forward?: Vec3, Up?: Vec3, MaxAngle?: number, Weight?: "
				"number }) -> integer",
				"Turns `joint` to look at Target. Shares maps joints above it to their part of the turn, relative to "
				"Share, its own (1). Forward and Up are directions in the joint's space (+Z and +Y). It turns by up to "
				"MaxAngle degrees (90), and back again for a target behind it. Adds or changes the element of the "
				"LookAt component for that joint and returns its number.",
				"Animation.SetLookAt(hero, \"Head\", { Target = ball, Shares = { Neck = 0.5 } })");
			function(
				"Animation.RemoveIK", "Animation.RemoveIK(entity: Entity, joint?: string|integer) -> integer",
				"Removes the IK elements whose end, tip or looking joint that is (all of them without one); returns "
				"how "
				"many.",
				"Animation.RemoveIK(hero, \"Foot.L\")");
			function(
				"Animation.Tween",
				"Animation.Tween(entity: Entity, field: string, to: number|Vec2|Vec3|Vec4|Quat|Color, duration: "
				"number, "
				"options?: string|{ Easing?: string, From?: number|Vec2|Vec3|Vec4|Quat|Color, Delay?: number, Mode?: "
				"\"Once\"|\"Loop\"|\"PingPong\" })",
				"Moves a component field (\"Transform.Translation\", \"Animator.Layers.1.Weight\") to a value over "
				"`duration` seconds, replacing a tween of that field. Easings: Linear and In, Out and InOut of Quad, "
				"Cubic, Sine, Expo, Back, Elastic and Bounce (\"QuadOut\").",
				"Animation.Tween(door, \"Transform.Translation.y\", 3, 1.5, \"SineInOut\")");
			function(
				"Animation.StopTween", "Animation.StopTween(entity: Entity, field?: string) -> integer",
				"Stops the tween of a field (all tweens without one) where it is; returns how many were stopped.",
				"Animation.StopTween(door, \"Transform.Translation.y\")");
		}
	}

	void RegisterAnimationScriptApi(ApiRegistry& registry)
	{
		registry.RegisterBinder("Animation", &BindAnimation);
		DocumentAnimation(registry);
	}
}
