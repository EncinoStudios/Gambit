#include "gbpch.h"

#include "Gambit/Physics/LuaBindings.h"

#include "Gambit/ECS/World.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Physics/PhysicsWorld.h"
#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/LuaBindings.h"

namespace Gambit
{
	namespace
	{
		constexpr float DefaultQueryDistance = 1000.0f;
		// Work units (CountScriptWork): a query visits a tree of bodies, its results become Lua values.
		constexpr uint64_t QueryWork = 500;
		constexpr uint64_t HitWork = 100;
		constexpr uint64_t CommandWork = 50;
		constexpr uint64_t BodyDrawWork = 1000;

		PhysicsWorld& RequirePhysics(ScriptEngine& engine, std::string_view function)
		{
			const World* world = engine.GetWorld();
			PhysicsWorld* physics = world != nullptr ? PhysicsWorld::Find(*world) : nullptr;
			if (physics == nullptr)
			{
				ThrowScriptError("{}: this world has no physics", function);
			}
			return *physics;
		}

		glm::vec3 CheckVector(const ScriptVec3& value, std::string_view function, std::string_view name)
		{
			const glm::vec3 vector = value.Get();
			const auto usable = [](float component) {
				return std::isfinite(component) && std::abs(component) <= PhysicsWorld::MaxQueryDistance;
			};
			if (!usable(vector.x) || !usable(vector.y) || !usable(vector.z))
			{
				ThrowScriptError(
					"{}: {}: the vector must be finite and at most {} long", function, name,
					PhysicsWorld::MaxQueryDistance);
			}
			return vector;
		}

		// Of a force or impulse: large bodies need large ones, so only the physics limits what comes of it (D-111).
		glm::vec3 CheckForce(const ScriptVec3& value, std::string_view function)
		{
			const glm::vec3 force = value.Get();
			if (!std::isfinite(force.x) || !std::isfinite(force.y) || !std::isfinite(force.z))
			{
				ThrowScriptError("{}: value: the vector must be finite", function);
			}
			return force;
		}

		float CheckDistance(const sol::object& value, std::string_view function)
		{
			const std::optional<double> distance =
				GetOptionalArgument<double>(value, std::format("{}: maxDistance", function), "a number");
			if (!distance)
			{
				return DefaultQueryDistance;
			}
			if (!(*distance > 0.0) || !(*distance <= PhysicsWorld::MaxQueryDistance))
			{
				ThrowScriptError(
					"{}: maxDistance must be above 0 and at most {}", function, PhysicsWorld::MaxQueryDistance);
			}
			return static_cast<float>(*distance);
		}

		// The members of a table argument; a member that is not known is an error that lists the known ones.
		void CheckKeys(const sol::table& table, std::string_view what, std::initializer_list<std::string_view> known)
		{
			for (const auto& [key, value] : table)
			{
				if (key.get_type() == sol::type::string
				    && std::ranges::find(known, key.template as<std::string_view>()) != known.end())
				{
					continue;
				}
				std::string list;
				for (const std::string_view name : known)
				{
					list += list.empty() ? "" : ", ";
					list += name;
				}
				const std::string name =
					key.get_type() == sol::type::string ? std::string(key.template as<std::string_view>()) : "?";
				ThrowScriptError("{}: unknown key '{}' (known keys: {})", what, name, list);
			}
		}

		sol::table RequireTable(const sol::object& value, std::string_view what)
		{
			if (value.get_type() != sol::type::table)
			{
				ThrowScriptError(
					"{}: expected a table, got {}", what, sol::type_name(value.lua_state(), value.get_type()));
			}
			return value.as<sol::table>();
		}

		QueryFilter CheckFilter(
			ScriptEngine& engine, const PhysicsWorld& physics, const sol::object& value, std::string_view function)
		{
			QueryFilter filter;
			if (!value.valid())
			{
				return filter;
			}
			const std::string what = std::format("{}: options", function);
			const sol::table options = RequireTable(value, what);
			CheckKeys(options, what, { "Layers", "IncludeSensors", "Ignore" });
			const sol::object layers = options.raw_get<sol::object>("Layers");
			if (layers.valid())
			{
				const sol::table names = RequireTable(layers, what + ".Layers");
				const size_t count = names.size();
				CountScriptWork(engine, count);
				filter.LayerMask = 0;
				for (size_t index = 1; index <= count; ++index)
				{
					const sol::object name = names.raw_get<sol::object>(index);
					if (name.get_type() != sol::type::string)
					{
						ThrowScriptError("{}.Layers: expected layer names", what);
					}
					const std::optional<uint32_t> layer = physics.FindLayer(name.as<std::string_view>());
					if (!layer)
					{
						ThrowScriptError("{}.Layers: unknown layer '{}'", what, name.as<std::string_view>());
					}
					filter.LayerMask |= 1u << *layer;
				}
			}
			const sol::object sensors = options.raw_get<sol::object>("IncludeSensors");
			filter.IncludeSensors =
				GetOptionalArgument<bool>(sensors, what + ".IncludeSensors", "a boolean").value_or(false);
			const sol::object ignore = options.raw_get<sol::object>("Ignore");
			if (ignore.valid())
			{
				if (!ignore.is<ScriptEntity>())
				{
					ThrowScriptError("{}.Ignore: expected an Entity", what);
				}
				filter.Ignore = ignore.as<const ScriptEntity&>().Id;
			}
			return filter;
		}

		float CheckSize(const sol::table& shape, const char* key, std::string_view function)
		{
			const sol::object value = shape.raw_get<sol::object>(key);
			const double size = value.get_type() == sol::type::number ? value.as<double>() : 0.0;
			if (!(size >= 0.001 && size <= 10000.0))
			{
				ThrowScriptError("{}: shape.{} must be a number from 0.001 to 10000", function, key);
			}
			return static_cast<float>(size);
		}

		QueryShape CheckShape(const sol::object& value, std::string_view function)
		{
			const std::string what = std::format("{}: shape", function);
			const sol::table table = RequireTable(value, what);
			const sol::object type = table.raw_get<sol::object>("Type");
			const std::string_view name =
				type.get_type() == sol::type::string ? type.as<std::string_view>() : std::string_view();
			QueryShape shape;
			if (name == "Sphere")
			{
				CheckKeys(table, what, { "Type", "Radius" });
				shape.Radius = CheckSize(table, "Radius", function);
				return shape;
			}
			if (name == "Capsule")
			{
				CheckKeys(table, what, { "Type", "Radius", "HalfHeight", "Rotation" });
				shape.Kind = QueryShape::Type::Capsule;
				shape.Radius = CheckSize(table, "Radius", function);
				shape.HalfHeight = CheckSize(table, "HalfHeight", function);
			}
			else if (name == "Box")
			{
				CheckKeys(table, what, { "Type", "HalfExtents", "Rotation" });
				shape.Kind = QueryShape::Type::Box;
				const sol::object extents = table.raw_get<sol::object>("HalfExtents");
				if (!extents.is<ScriptVec3>())
				{
					ThrowScriptError("{}.HalfExtents: expected a Vec3", what);
				}
				shape.HalfExtents = CheckVector(extents.as<const ScriptVec3&>(), function, "shape.HalfExtents");
				const glm::vec3& half = shape.HalfExtents;
				if (std::min({ half.x, half.y, half.z }) < 0.001f || std::max({ half.x, half.y, half.z }) > 10000.0f)
				{
					ThrowScriptError("{}.HalfExtents must be from 0.001 to 10000", what);
				}
			}
			else
			{
				ThrowScriptError("{}.Type must be \"Sphere\", \"Box\" or \"Capsule\"", what);
			}
			const sol::object rotation = table.raw_get<sol::object>("Rotation");
			if (rotation.valid())
			{
				if (!rotation.is<ScriptQuat>())
				{
					ThrowScriptError("{}.Rotation: expected a Quat", what);
				}
				shape.Rotation = rotation.as<const ScriptQuat&>().Get();
				const float length = glm::length(shape.Rotation);
				if (!std::isfinite(length) || length < 1.0e-3f)
				{
					ThrowScriptError("{}.Rotation: not a rotation", what);
				}
			}
			return shape;
		}

		sol::table MakeHit(sol::state_view lua, ScriptEngine& engine, const RayHit& hit)
		{
			sol::table result = lua.create_table(0, 5);
			result["Entity"] = MakeEntityObject(lua, engine, hit.Entity);
			result["Point"] = ScriptVec3(hit.Point);
			result["Normal"] = ScriptVec3(hit.Normal);
			result["Distance"] = hit.Distance;
			result["Fraction"] = hit.Fraction;
			return result;
		}

		glm::vec3 CheckDirection(const ScriptVec3& value, std::string_view function)
		{
			const glm::vec3 direction = CheckVector(value, function, "direction");
			if (!(glm::length(direction) > 1.0e-6f))
			{
				ThrowScriptError("{}: direction: the vector has no direction", function);
			}
			return direction;
		}

		std::optional<glm::vec3> CheckPointArgument(const sol::object& value, std::string_view function)
		{
			if (!value.valid())
			{
				return std::nullopt;
			}
			if (!value.is<ScriptVec3>())
			{
				ThrowScriptError("{}: point: expected a Vec3 or nil", function);
			}
			return CheckVector(value.as<const ScriptVec3&>(), function, "point");
		}

		void AddCommand(
			ScriptEngine& engine, const ScriptEntity& target, const ScriptVec3& value, const sol::object& point,
			PhysicsCommands::Kind kind, std::string_view function)
		{
			CountScriptWork(engine, CommandWork);
			PhysicsWorld& physics = RequirePhysics(engine, function);
			const Entity entity = ResolveEntity(engine, target);
			if (!entity.HasComponent<RigidBodyComponent>())
			{
				ThrowScriptError("{}: '{}' has no RigidBody", function, entity.GetName());
			}
			const glm::vec3 amount = CheckForce(value, function);
			const std::optional<glm::vec3> at = CheckPointArgument(point, function);
			PhysicsCommands& commands = physics.GetCommands();
			bool added = false;
			switch (kind)
			{
				case PhysicsCommands::Kind::Force:
					added = commands.AddForce(target.Id, amount, at);
					break;
				case PhysicsCommands::Kind::Impulse:
					added = commands.AddImpulse(target.Id, amount, at);
					break;
				case PhysicsCommands::Kind::Torque:
					added = commands.AddTorque(target.Id, amount);
					break;
				case PhysicsCommands::Kind::AngularImpulse:
					added = commands.AddAngularImpulse(target.Id, amount);
					break;
			}
			if (!added)
			{
				ThrowScriptError("{}: too many forces queued before the physics step", function);
			}
		}

		void BindQueries(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["Raycast"] = [engine](
								   const ScriptVec3& origin, const ScriptVec3& direction, sol::object distance,
								   sol::object options, sol::this_state state) -> sol::object {
				constexpr std::string_view Function = "Physics.Raycast";
				CountScriptWork(*engine, QueryWork);
				const PhysicsWorld& physics = RequirePhysics(*engine, Function);
				const std::optional<RayHit> hit = physics.Raycast(
					CheckVector(origin, Function, "origin"), CheckDirection(direction, Function),
					CheckDistance(distance, Function), CheckFilter(*engine, physics, options, Function));
				sol::state_view lua(state);
				return hit ? sol::object(MakeHit(lua, *engine, *hit)) : sol::object(sol::lua_nil);
			};
			table["RaycastAll"] = [engine](
									  const ScriptVec3& origin, const ScriptVec3& direction, sol::object distance,
									  sol::object options, sol::this_state state) {
				constexpr std::string_view Function = "Physics.RaycastAll";
				CountScriptWork(*engine, QueryWork);
				const PhysicsWorld& physics = RequirePhysics(*engine, Function);
				const std::vector<RayHit> hits = physics.RaycastAll(
					CheckVector(origin, Function, "origin"), CheckDirection(direction, Function),
					CheckDistance(distance, Function), CheckFilter(*engine, physics, options, Function));
				CountScriptWork(*engine, HitWork * hits.size());
				sol::state_view lua(state);
				sol::table result = lua.create_table(static_cast<int>(hits.size()), 0);
				for (size_t index = 0; index < hits.size(); ++index)
				{
					result[index + 1] = MakeHit(lua, *engine, hits[index]);
				}
				return result;
			};
			table["ShapeCast"] = [engine](
									 sol::object shape, const ScriptVec3& origin, const ScriptVec3& direction,
									 sol::object distance, sol::object options, sol::this_state state) -> sol::object {
				constexpr std::string_view Function = "Physics.ShapeCast";
				CountScriptWork(*engine, QueryWork);
				const PhysicsWorld& physics = RequirePhysics(*engine, Function);
				const std::optional<RayHit> hit = physics.ShapeCast(
					CheckShape(shape, Function), CheckVector(origin, Function, "origin"),
					CheckDirection(direction, Function), CheckDistance(distance, Function),
					CheckFilter(*engine, physics, options, Function));
				sol::state_view lua(state);
				return hit ? sol::object(MakeHit(lua, *engine, *hit)) : sol::object(sol::lua_nil);
			};
			table["Overlap"] =
				[engine](sol::object shape, const ScriptVec3& position, sol::object options, sol::this_state state) {
					constexpr std::string_view Function = "Physics.Overlap";
					CountScriptWork(*engine, QueryWork);
					const PhysicsWorld& physics = RequirePhysics(*engine, Function);
					const std::vector<UUID> entities = physics.Overlap(
						CheckShape(shape, Function), CheckVector(position, Function, "position"),
						CheckFilter(*engine, physics, options, Function));
					CountScriptWork(*engine, HitWork * entities.size());
					sol::state_view lua(state);
					sol::table result = lua.create_table(static_cast<int>(entities.size()), 0);
					for (size_t index = 0; index < entities.size(); ++index)
					{
						result[index + 1] = MakeEntityObject(lua, *engine, entities[index]);
					}
					return result;
				};
		}

		void BindForces(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["AddForce"] = [engine](const ScriptEntity& entity, const ScriptVec3& force, sol::object point) {
				AddCommand(*engine, entity, force, point, PhysicsCommands::Kind::Force, "Physics.AddForce");
			};
			table["AddImpulse"] = [engine](const ScriptEntity& entity, const ScriptVec3& impulse, sol::object point) {
				AddCommand(*engine, entity, impulse, point, PhysicsCommands::Kind::Impulse, "Physics.AddImpulse");
			};
			table["AddTorque"] = [engine](const ScriptEntity& entity, const ScriptVec3& torque) {
				AddCommand(*engine, entity, torque, {}, PhysicsCommands::Kind::Torque, "Physics.AddTorque");
			};
			table["AddAngularImpulse"] = [engine](const ScriptEntity& entity, const ScriptVec3& impulse) {
				AddCommand(
					*engine, entity, impulse, {}, PhysicsCommands::Kind::AngularImpulse, "Physics.AddAngularImpulse");
			};
		}

		void BindState(ScriptBindingContext& context, sol::table& table)
		{
			ScriptEngine* engine = &context.GetEngine();
			table["SetVelocity"] = [engine](const ScriptEntity& target, const ScriptVec3& linear, sol::object angular) {
				constexpr std::string_view Function = "Physics.SetVelocity";
				CountScriptWork(*engine, CommandWork);
				Entity entity = ResolveEntity(*engine, target);
				const glm::vec3 velocity = CheckVector(linear, Function, "linear");
				std::optional<glm::vec3> spin;
				if (angular.valid())
				{
					if (!angular.is<ScriptVec3>())
					{
						ThrowScriptError("{}: angular: expected a Vec3 or nil", Function);
					}
					spin = CheckVector(angular.as<const ScriptVec3&>(), Function, "angular");
				}
				if (auto* character = entity.TryGetComponent<CharacterControllerComponent>())
				{
					character->Velocity = velocity;
				}
				else if (auto* body = entity.TryGetComponent<RigidBodyComponent>())
				{
					body->LinearVelocity = velocity;
					body->AngularVelocity = spin.value_or(body->AngularVelocity);
				}
				else
				{
					ThrowScriptError("{}: '{}' has no RigidBody or CharacterController", Function, entity.GetName());
				}
			};
			table["GetVelocity"] = [engine](const ScriptEntity& target) {
				CountScriptWork(*engine, CommandWork);
				const Entity entity = ResolveEntity(*engine, target);
				if (const auto* character = entity.TryGetComponent<CharacterControllerComponent>())
				{
					return std::tuple(ScriptVec3(character->Velocity), ScriptVec3(glm::vec3(0.0f)));
				}
				if (const auto* body = entity.TryGetComponent<RigidBodyComponent>())
				{
					return std::tuple(ScriptVec3(body->LinearVelocity), ScriptVec3(body->AngularVelocity));
				}
				ThrowScriptError("Physics.GetVelocity: '{}' has no RigidBody or CharacterController", entity.GetName());
			};
			table["MoveCharacter"] = [engine](const ScriptEntity& target, const ScriptVec3& velocity) {
				constexpr std::string_view Function = "Physics.MoveCharacter";
				CountScriptWork(*engine, CommandWork);
				Entity entity = ResolveEntity(*engine, target);
				auto* character = entity.TryGetComponent<CharacterControllerComponent>();
				if (character == nullptr)
				{
					ThrowScriptError("{}: '{}' has no CharacterController", Function, entity.GetName());
				}
				character->DesiredVelocity = CheckVector(velocity, Function, "velocity");
			};
			table["SetGravity"] = [engine](const ScriptVec3& gravity) {
				CountScriptWork(*engine, QueryWork);
				PhysicsWorld& physics = RequirePhysics(*engine, "Physics.SetGravity");
				if (!physics.SetGravity(gravity.Get()))
				{
					ThrowScriptError(
						"Physics.SetGravity: every axis must be finite and at most {}", PhysicsSettings::MaxGravity);
				}
			};
			table["GetGravity"] = [engine]() {
				return ScriptVec3(RequirePhysics(*engine, "Physics.GetGravity").GetGravity());
			};
			table["DrawColliders"] = [engine](sol::object duration) {
				constexpr std::string_view Function = "Physics.DrawColliders";
				const PhysicsWorld& physics = RequirePhysics(*engine, Function);
				const std::optional<double> seconds =
					GetOptionalArgument<double>(duration, std::format("{}: duration", Function), "a number of seconds");
				if (seconds && !(*seconds >= 0.0 && std::isfinite(*seconds)))
				{
					ThrowScriptError("{}: the duration must be zero or more seconds", Function);
				}
				CountScriptWork(*engine, BodyDrawWork * (physics.GetBodyCount() + physics.GetCharacterCount()));
				physics.DrawColliders(engine->GetDebugDraw(), static_cast<float>(seconds.value_or(0.0)));
			};
		}

		void BindPhysics(ScriptBindingContext& context)
		{
			sol::table table = context.GetLua().create_table();
			context.GetGlobals()["Physics"] = table;
			BindQueries(context, table);
			BindForces(context, table);
			BindState(context, table);
		}

		void DocumentTypes(ApiRegistry& registry)
		{
			const auto type = [&](std::string_view name, std::string_view description, std::string_view example) {
				registry.Document(name, ApiEntryKind::Type, name, description, example);
			};
			const auto member = [&](std::string_view owner, std::string_view name, std::string_view fieldType,
			                        std::string_view description) {
				const std::string entry =
					std::format("{}.{}", owner, name.ends_with('?') ? name.substr(0, name.size() - 1) : name);
				registry.Document(
					entry, ApiEntryKind::Property, std::format("{}.{}: {}", owner, name, fieldType), description,
					std::format("local value = {}", entry));
			};
			type("RayHit", "What a ray or shape cast found.", "local hit = Physics.Raycast(origin, Vec3(0, -1, 0))");
			member("RayHit", "Entity", "Entity", "The entity of the body that was hit.");
			member("RayHit", "Point", "Vec3", "Where it was hit.");
			member("RayHit", "Normal", "Vec3", "The surface's normal there, towards the origin of the query.");
			member("RayHit", "Distance", "number", "How far along the direction.");
			member("RayHit", "Fraction", "number", "Distance as a share of maxDistance.");

			type("PhysicsQueryOptions", "What a query looks at.", "{ Layers = { \"Default\" }, Ignore = self }");
			member("PhysicsQueryOptions", "Layers?", "string[]", "The collision layers to look at (default: all).");
			member("PhysicsQueryOptions", "IncludeSensors?", "boolean", "Whether sensors are hit (default: no).");
			member("PhysicsQueryOptions", "Ignore?", "Entity", "An entity whose body is not hit.");

			type("PhysicsShape", "The volume of a shape cast or overlap.", "{ Type = \"Sphere\", Radius = 0.5 }");
			member("PhysicsShape", "Type", "\"Sphere\"|\"Box\"|\"Capsule\"", "The kind of volume.");
			member("PhysicsShape", "Radius?", "number", "Of a sphere or capsule.");
			member("PhysicsShape", "HalfHeight?", "number", "Of a capsule's straight part, along its Y axis.");
			member("PhysicsShape", "HalfExtents?", "Vec3", "Of a box.");
			member("PhysicsShape", "Rotation?", "Quat", "Of a box or capsule.");
		}

		void DocumentPhysics(ApiRegistry& registry)
		{
			const auto function = [&](std::string_view name, std::string_view signature, std::string_view description,
			                          std::string_view example) {
				registry.Document(name, ApiEntryKind::Function, signature, description, example);
			};
			registry.Document(
				"Physics", ApiEntryKind::Table, "Physics",
				"Queries and control of the simulation's bodies (docs/guides/Physics.md). Queries see the bodies as "
				"the last physics step left them. Contacts are world events: world:Events(\"CollisionEnter\"), "
				"CollisionStay, CollisionExit, TriggerEnter, TriggerExit and JointBroken.",
				"local hit = Physics.Raycast(Vec3(0, 10, 0), Vec3(0, -1, 0))");
			function(
				"Physics.Raycast",
				"Physics.Raycast(origin: Vec3, direction: Vec3, maxDistance?: number, options?: PhysicsQueryOptions) "
				"-> RayHit?",
				"The nearest hit of a ray (maxDistance default 1000).",
				"local hit = Physics.Raycast(eye, forward, 50, { Ignore = self })");
			function(
				"Physics.RaycastAll",
				"Physics.RaycastAll(origin: Vec3, direction: Vec3, maxDistance?: number, options?: "
				"PhysicsQueryOptions) -> RayHit[]",
				"Every hit of a ray, nearest first: a body with several shapes may appear more than once.",
				"for _, hit in ipairs(Physics.RaycastAll(origin, direction)) do end");
			function(
				"Physics.ShapeCast",
				"Physics.ShapeCast(shape: PhysicsShape, origin: Vec3, direction: Vec3, maxDistance?: number, options?: "
				"PhysicsQueryOptions) -> RayHit?",
				"The first body a volume moving along the direction touches; Distance is how far it moved.",
				"Physics.ShapeCast({ Type = \"Sphere\", Radius = 0.5 }, origin, forward, 10)");
			function(
				"Physics.Overlap",
				"Physics.Overlap(shape: PhysicsShape, position: Vec3, options?: PhysicsQueryOptions) -> Entity[]",
				"The entities whose bodies are in the volume, ordered by UUID.",
				"local near = Physics.Overlap({ Type = \"Sphere\", Radius = 3 }, position)");
			function(
				"Physics.AddForce", "Physics.AddForce(entity: Entity, force: Vec3, point?: Vec3)",
				"A force (N) on a dynamic body for the next physics step, at a point of the world or its centre of "
				"mass.",
				"Physics.AddForce(self, Vec3(0, 100, 0))");
			function(
				"Physics.AddImpulse", "Physics.AddImpulse(entity: Entity, impulse: Vec3, point?: Vec3)",
				"An impulse (N s) on a dynamic body before the next physics step.",
				"Physics.AddImpulse(ball, Vec3(0, 0, -5))");
			function(
				"Physics.AddTorque", "Physics.AddTorque(entity: Entity, torque: Vec3)",
				"A torque (N m) on a dynamic body for the next physics step.",
				"Physics.AddTorque(wheel, Vec3(0, 10, 0))");
			function(
				"Physics.AddAngularImpulse", "Physics.AddAngularImpulse(entity: Entity, impulse: Vec3)",
				"An angular impulse (N m s) on a dynamic body before the next physics step.",
				"Physics.AddAngularImpulse(wheel, Vec3(0, 1, 0))");
			function(
				"Physics.SetVelocity", "Physics.SetVelocity(entity: Entity, linear: Vec3, angular?: Vec3)",
				"Sets RigidBody.LinearVelocity (and AngularVelocity), or a character's Velocity, of which Y counts: a "
				"launch, on the ground or in the air. What a character walks is up to MoveCharacter.",
				"Physics.SetVelocity(ball, Vec3(0, 5, 0))");
			function(
				"Physics.GetVelocity", "Physics.GetVelocity(entity: Entity) -> Vec3, Vec3",
				"The linear and angular velocity of a body or character.",
				"local linear, angular = Physics.GetVelocity(ball)");
			function(
				"Physics.MoveCharacter", "Physics.MoveCharacter(entity: Entity, velocity: Vec3)",
				"Sets the velocity a CharacterController should walk with (DesiredVelocity). A positive Y jumps when "
				"it stands on ground. With a GravityFactor of 0 it follows all of it (climbing, flying).",
				"Physics.MoveCharacter(player, Vec3(2, 0, 0))");
			function(
				"Physics.SetGravity", "Physics.SetGravity(gravity: Vec3)", "The gravity of this world (m/s^2).",
				"Physics.SetGravity(Vec3(0, -3.7, 0))");
			function(
				"Physics.GetGravity", "Physics.GetGravity() -> Vec3", "The gravity of this world.",
				"local down = Physics.GetGravity()");
			function(
				"Physics.DrawColliders", "Physics.DrawColliders(duration?: number)",
				"Draws the outlines of every collider (debugging).", "Physics.DrawColliders()");
		}
	}

	void RegisterPhysicsScriptApi(ApiRegistry& registry)
	{
		registry.RegisterBinder("Physics", &BindPhysics);
		DocumentPhysics(registry);
		DocumentTypes(registry);
	}
}
