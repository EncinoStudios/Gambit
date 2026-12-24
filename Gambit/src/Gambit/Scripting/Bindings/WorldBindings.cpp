#include "gbpch.h"

#include "Gambit/Core/Utf8.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Math/Random.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"

#include <entt/entity/runtime_view.hpp>

#include <memory>
#include <type_traits>

// World (D-041): what systems receive as `world`. Structural changes from Lua (Spawn, Destroy, Entity:Add/Remove) are
// immediate; queries iterate a snapshot of the matching entities taken when the loop starts and skip the ones that no
// longer match (destroyed, disabled, a component removed) when their turn comes, so changing the world while iterating
// is safe and deterministic.

namespace Gambit
{
	namespace
	{
		using Bindings::ScriptWorld;

		struct ScriptRandom
		{
			ScriptEngine* Engine = nullptr;
		};

		// What creating an entity and visiting one cost (CountScriptWork).
		constexpr uint64_t SpawnWork = 200;
		constexpr uint64_t VisitWork = 4;

		World& GetWorld(const ScriptWorld& self)
		{
			return *self.Engine->GetWorld();
		}

		std::vector<const ComponentInfo*>
		ComponentTypes(ScriptEngine& engine, const sol::variadic_args& names, std::string_view function)
		{
			if (names.size() == 0)
			{
				ThrowScriptError("World:{}: name at least one component", function);
			}
			std::vector<const ComponentInfo*> types;
			for (const sol::stack_proxy name : names)
			{
				if (name.get_type() != sol::type::string)
				{
					ThrowScriptError("World:{}: components are named by strings", function);
				}
				const ComponentInfo& type = Bindings::FindComponentType(engine, name.as<std::string_view>());
				if (std::ranges::find(types, &type) != types.end())
				{
					ThrowScriptError("World:{}: the component {} is named twice", function, type.GetName());
				}
				types.push_back(&type);
			}
			return types;
		}

		bool Matches(World& world, Entity entity, std::span<const ComponentInfo* const> types)
		{
			return entity && world.IsActive(entity)
				&& std::ranges::all_of(types, [&](const ComponentInfo* info) { return info->Has(entity); });
		}

		// The active entities that have every component, in the order of the smallest storage (deterministic: it
		// depends only on the operations that built the world).
		std::vector<UUID> Snapshot(ScriptEngine& engine, std::span<const ComponentInfo* const> types)
		{
			World& world = *engine.GetWorld();
			entt::const_runtime_view view;
			for (const ComponentInfo* info : types)
			{
				const entt::sparse_set* storage = info->FindStorage(std::as_const(world));
				if (storage == nullptr)
				{
					return {};
				}
				view.iterate(*storage);
			}
			const ComponentInfo& inactive = world.GetTypeRegistry().GetComponent<InactiveComponent>();
			if (const entt::sparse_set* storage = inactive.FindStorage(std::as_const(world)); storage != nullptr)
			{
				view.exclude(*storage);
			}
			CountScriptWork(engine, view.size_hint() * VisitWork); // the size of the smallest storage
			std::vector<UUID> entities;
			const entt::registry& registry = world.GetRegistry();
			for (const entt::entity handle : view)
			{
				entities.push_back(registry.get<IDComponent>(handle).ID);
			}
			return entities;
		}

		void PushMatch(
			sol::variadic_results& results, sol::state_view lua, ScriptEngine& engine, UUID entity,
			std::span<const ComponentInfo* const> types)
		{
			results.push_back(MakeEntityObject(lua, engine, entity));
			for (const ComponentInfo* info : types)
			{
				results.push_back(Bindings::MakeComponentProxy(lua, engine, entity, *info));
			}
		}

		// A query in progress: this header, the component types and the UUIDs of the snapshot in one block of Lua
		// memory, so that the memory limit covers it and the garbage collector knows its size.
		struct QueryState
		{
			size_t TypeCount = 0;
			size_t EntityCount = 0;
			size_t Next = 0;

			[[nodiscard]] const ComponentInfo** GetTypes() noexcept
			{
				return reinterpret_cast<const ComponentInfo**>(this + 1);
			}
			[[nodiscard]] UUID* GetEntities() noexcept { return reinterpret_cast<UUID*>(GetTypes() + TypeCount); }
		};
		static_assert(alignof(QueryState) == alignof(const ComponentInfo*) && alignof(UUID) <= alignof(QueryState));
		static_assert(std::is_trivially_copyable_v<UUID> && std::is_trivially_destructible_v<QueryState>);

		// The iterator of a query; its upvalue is the QueryState.
		int NextMatch(lua_State* lua)
		{
			ScriptEngine& engine = GetScriptEngine(lua);
			World& world = *engine.GetWorld();
			auto& state = *static_cast<QueryState*>(lua_touserdata(lua, lua_upvalueindex(1)));
			const std::span<const ComponentInfo* const> types(state.GetTypes(), state.TypeCount);
			while (state.Next < state.EntityCount)
			{
				const UUID id = state.GetEntities()[state.Next++];
				if (Matches(world, world.TryGetEntity(id), types))
				{
					sol::variadic_results results;
					PushMatch(results, lua, engine, id, types);
					return sol::stack::push(lua, results);
				}
			}
			return 0;
		}

		// for entity, a, b in world:Query("A", "B") do ... end
		sol::object Query(const ScriptWorld& self, sol::variadic_args names, sol::this_state lua)
		{
			const std::vector<const ComponentInfo*> types = ComponentTypes(*self.Engine, names, "Query");
			const std::vector<UUID> entities = Snapshot(*self.Engine, types);
			void* block = lua_newuserdatauv(
				lua, sizeof(QueryState) + types.size() * sizeof(types[0]) + entities.size() * sizeof(UUID), 0);
			auto* state = new (block) QueryState{ .TypeCount = types.size(), .EntityCount = entities.size() };
			std::uninitialized_copy(types.begin(), types.end(), state->GetTypes());
			std::uninitialized_copy(entities.begin(), entities.end(), state->GetEntities());
			lua_pushcclosure(lua, &NextMatch, 1);
			return sol::stack::pop<sol::object>(lua);
		}

		sol::variadic_results QueryFirst(const ScriptWorld& self, sol::variadic_args names, sol::this_state lua)
		{
			ScriptEngine& engine = *self.Engine;
			const std::vector<const ComponentInfo*> types = ComponentTypes(engine, names, "QueryFirst");
			sol::variadic_results results;
			const std::vector<UUID> entities = Snapshot(engine, types);
			if (!entities.empty())
			{
				PushMatch(results, lua, engine, entities.front(), types);
			}
			else
			{
				results.push_back(sol::make_object(lua, sol::lua_nil));
			}
			return results;
		}

		int64_t Count(const ScriptWorld& self, sol::variadic_args names)
		{
			const std::vector<const ComponentInfo*> types = ComponentTypes(*self.Engine, names, "Count");
			return static_cast<int64_t>(Snapshot(*self.Engine, types).size());
		}

		std::string CheckName(std::string_view name, std::string_view function)
		{
			if (!IsValidUtf8(name))
			{
				ThrowScriptError("World:{}: the name is not valid UTF-8", function);
			}
			return std::string(name);
		}

		// world:Spawn(name?, components?) or world:Spawn(components)
		sol::object Spawn(const ScriptWorld& self, sol::variadic_args args, sol::this_state lua)
		{
			ScriptEngine& engine = *self.Engine;
			World& world = GetWorld(self);
			CountScriptWork(engine, SpawnWork);
			if (world.GetFreeEntityCount() == 0)
			{
				ThrowScriptError("World:Spawn: the world is full ({} entities)", world.GetEntityCount());
			}
			std::string name;
			sol::object components = sol::make_object(lua, sol::lua_nil);
			for (size_t index = 0; index < args.size(); ++index)
			{
				const sol::type kind = args[index].get_type();
				if (index == 0 && kind == sol::type::string)
				{
					name = CheckName(args[index].as<std::string_view>(), "Spawn");
				}
				else if (kind == sol::type::table && components.get_type() == sol::type::lua_nil)
				{
					components = args[index].as<sol::object>();
				}
				else if (kind != sol::type::lua_nil)
				{
					ThrowScriptError(
						"World:Spawn: expected a name and/or a table of components, got {} as argument {}",
						args[index].get_type() == sol::type::userdata
							? GetLuaTypeName(lua.lua_state(), args[index].stack_index())
							: std::format("a {}", sol::type_name(lua, kind)),
						index + 1);
				}
			}

			// Check every component before the entity exists, then add them in name order.
			std::vector<std::pair<const ComponentInfo*, sol::object>> added;
			if (components.get_type() == sol::type::table)
			{
				for (const auto& [key, values] : components.as<sol::table>())
				{
					if (key.get_type() != sol::type::string)
					{
						ThrowScriptError("World:Spawn: components are named by strings");
					}
					const ComponentInfo& info = Bindings::FindComponentType(engine, key.as<std::string_view>());
					if (info.HasFlag(ComponentFlags::Internal))
					{
						ThrowScriptError("World:Spawn: the {} component is managed by the engine", info.GetName());
					}
					added.emplace_back(&info, values);
				}
			}
			std::ranges::sort(added, {}, [](const auto& entry) { return std::string_view(entry.first->GetName()); });

			const RandomState random = world.GetRandom().GetState();
			const Entity entity = world.CreateEntity(name);
			try
			{
				for (const auto& [info, values] : added)
				{
					if (!info->Has(entity)) // every entity has a Tag already
					{
						GB_CORE_VERIFY(info->Add(entity) != nullptr, "adding {} failed", info->GetName());
					}
					Bindings::AssignComponentFields(engine, entity, *info, values);
				}
			}
			catch (...)
			{
				// A bad component spawns nothing: the world is as it was, the generator that made the UUID included.
				world.DestroyEntity(entity);
				GB_CORE_VERIFY(world.GetRandom().SetState(random), "the state of the generator is valid");
				throw;
			}
			return MakeEntityObject(lua, engine, entity.GetUUID());
		}

		void Destroy(const ScriptWorld& self, const ScriptEntity& entity)
		{
			GetWorld(self).DestroyEntity(ResolveEntity(*self.Engine, entity));
		}

		sol::object Find(const ScriptWorld& self, std::string_view name, sol::this_state lua)
		{
			CountScriptWork(*self.Engine, GetWorld(self).GetEntityCount() * VisitWork);
			const Entity entity = GetWorld(self).FindEntityByName(name);
			return entity ? MakeEntityObject(lua, *self.Engine, entity.GetUUID()) : sol::make_object(lua, sol::lua_nil);
		}

		sol::object FindByUUID(const ScriptWorld& self, std::string_view text, sol::this_state lua)
		{
			const std::optional<UUID> id = UUID::Parse(text);
			if (!id.has_value())
			{
				ThrowScriptError("World:FindByUUID: '{}' is not a UUID (\"0x\" and 1 to 16 hex digits)", text);
			}
			return GetWorld(self).ContainsEntity(*id) ? MakeEntityObject(lua, *self.Engine, *id)
													  : sol::make_object(lua, sol::lua_nil);
		}

		Random& GetRandom(const ScriptRandom& self)
		{
			return self.Engine->GetRandom();
		}

		double RandomRange(const ScriptRandom& self, double minimum, double maximum)
		{
			if (!(minimum <= maximum))
			{
				ThrowScriptError("Random:Range: min ({}) is greater than max ({})", minimum, maximum);
			}
			const auto low = static_cast<float>(minimum);
			const auto high = static_cast<float>(maximum);
			if (!std::isfinite(high - low))
			{
				ThrowScriptError("Random:Range: {} to {} is not a range of finite floats", minimum, maximum);
			}
			return static_cast<double>(GetRandom(self).RangeFloat(low, high));
		}

		int64_t RandomInt(const ScriptRandom& self, int64_t minimum, int64_t maximum)
		{
			if (minimum > maximum)
			{
				ThrowScriptError("Random:Int: min ({}) is greater than max ({})", minimum, maximum);
			}
			return GetRandom(self).RangeInt(minimum, maximum);
		}

		void BindWorld(ScriptBindingContext& context)
		{
			sol::state_view& lua = context.GetLua();
			ScriptEngine& engine = context.GetEngine();

			sol::usertype<ScriptRandom> random = context.NewType<ScriptRandom>("Random", sol::no_constructor);
			random["Float"] = [](const ScriptRandom& self) {
				return static_cast<double>(GetRandom(self).NextFloat01());
			};
			random["Range"] = &RandomRange;
			random["Int"] = &RandomInt;
			random["Bool"] = [](const ScriptRandom& self, sol::object probability) {
				const std::optional<double> chance =
					GetOptionalArgument<double>(probability, "Random:Bool: probability", "a number");
				return GetRandom(self).NextBool(static_cast<float>(chance.value_or(0.5)));
			};
			random["Gaussian"] = [](const ScriptRandom& self, sol::object mean, sol::object deviation) {
				const std::optional<double> center =
					GetOptionalArgument<double>(mean, "Random:Gaussian: mean", "a number");
				const std::optional<double> spread =
					GetOptionalArgument<double>(deviation, "Random:Gaussian: deviation", "a number");
				return static_cast<double>(GetRandom(self).NextGaussian(
					static_cast<float>(center.value_or(0.0)), static_cast<float>(spread.value_or(1.0))));
			};
			random["InsideUnitSphere"] = [](const ScriptRandom& self) {
				return ScriptVec3{ GetRandom(self).InsideUnitSphere() };
			};

			sol::usertype<ScriptWorld> type = context.NewType<ScriptWorld>("World", sol::no_constructor);
			type["Spawn"] = &Spawn;
			type["Destroy"] = &Destroy;
			type["Find"] = &Find;
			type["FindByUUID"] = &FindByUUID;
			type["Query"] = &Query;
			type["QueryFirst"] = &QueryFirst;
			type["Count"] = &Count;
			type["Tick"] =
				sol::property([](const ScriptWorld& self) { return static_cast<int64_t>(GetWorld(self).GetTick()); });
			type["Time"] = sol::property([](const ScriptWorld& self) { return GetWorld(self).GetTime(); });
			type["DeltaTime"] = sol::property(
				[](const ScriptWorld& self) { return static_cast<double>(GetWorld(self).GetDeltaTime()); });
			type["Random"] = sol::property([](const ScriptWorld& self) { return ScriptRandom{ self.Engine }; });

			if (engine.GetWorld() != nullptr)
			{
				lua.registry()[Bindings::WorldObjectKey] = ScriptWorld{ &engine };
			}
		}

		// The declaration of a query for the editor stubs: up to eight components are proxies of their own types.
		// `results` is what it returns, with a place for those types.
		std::string QueryStub(std::string_view name, std::string_view results)
		{
			constexpr std::string_view Types = "ABCDEFGH";
			std::string stub = "---@generic A, B, C, D, E, F, G, H\n";
			std::string types;
			std::string arguments;
			for (const char type : Types)
			{
				const char parameter = static_cast<char>(type - 'A' + 'a');
				stub += std::format(
					"---@param {}{} `{}`Component|ComponentName\n", parameter, type == 'A' ? "" : "?", type);
				types += std::format("{}{}", types.empty() ? "" : ", ", type);
				arguments += std::format("{}, ", parameter);
			}
			return stub
				+ std::format(
					   "---@param ... ComponentName\n---@return {}\nfunction World:{}({}...) end",
					   std::vformat(results, std::make_format_args(types)), name, arguments);
		}

		void DocumentWorld(ApiRegistry& registry)
		{
			registry.Document(
				"World", ApiEntryKind::Type, "World",
				"The simulated world, which systems receive as their first argument. Structural changes (Spawn, "
				"Destroy, Entity:Add/Remove) happen at once; queries iterate a snapshot and skip entities that stopped "
				"matching.",
				"OnUpdate = function(world, dt) print(world.Tick) end");
			registry
				.Document(
					"World:Spawn", ApiEntryKind::Method,
					"World:Spawn(name?: string, components?: table<ComponentName, table>) -> Entity",
					"Creates an entity (its UUID comes from the world's Random) with the components the table names, "
					"each "
					"with its defaults and the fields given. Nothing is created when a component or value is wrong.",
					"local e = world:Spawn(\"Bullet\", { Transform = { Translation = Vec3(0, 1, 0) }, Velocity = {} })")
				.OwnArgumentMessages = true; // `name` is a name or the table of components
			registry.Document(
				"World:Destroy", ApiEntryKind::Method, "World:Destroy(entity: Entity)",
				"Destroys the entity and its descendants at once.", "world:Destroy(bullet)");
			registry.Document(
				"World:Find", ApiEntryKind::Method, "World:Find(name: string) -> Entity?",
				"The entity with this name (the one with the smallest UUID when several have it), or nil.",
				"local player = world:Find(\"Player\")");
			registry.Document(
				"World:FindByUUID", ApiEntryKind::Method, "World:FindByUUID(uuid: string) -> Entity?",
				"The entity with this UUID (\"0x...\"), or nil.", "local e = world:FindByUUID(saved.UUID)");
			registry
				.Document(
					"World:Query", ApiEntryKind::Method, "World:Query(...: ComponentName) -> iterator",
					"Iterates the active entities that have every named component: each step yields the entity and a "
					"proxy "
					"of each component. Iterates a snapshot; entities destroyed or changed during the loop are skipped "
					"when "
					"they no longer match.",
					"for entity, transform, spin in world:Query(\"Transform\", \"Spin\") do ... end")
				.Stub = QueryStub("Query", "fun(): Entity, {}");
			registry
				.Document(
					"World:QueryFirst", ApiEntryKind::Method, "World:QueryFirst(...: ComponentName) -> Entity?, ...",
					"The first entity of World:Query and its component proxies, or nil.",
					"local camera, transform = world:QueryFirst(\"Camera\", \"Transform\")")
				.Stub = QueryStub("QueryFirst", "Entity?, {}");
			registry.Document(
				"World:Count", ApiEntryKind::Method, "World:Count(...: ComponentName) -> integer",
				"The number of active entities with every named component (at least one).",
				"local enemies = world:Count(\"Enemy\")");
			registry.Document(
				"World.Tick", ApiEntryKind::Property, "World.Tick: integer",
				"The number of the current simulation tick (the first is 1).", "if world.Tick % 60 == 0 then ... end");
			registry.Document(
				"World.Time", ApiEntryKind::Property, "World.Time: number",
				"Simulated seconds so far, this tick included.", "local t = world.Time");
			registry.Document(
				"World.DeltaTime", ApiEntryKind::Property, "World.DeltaTime: number",
				"The fixed time step of the current tick in seconds.",
				"position = position + velocity * world.DeltaTime");
			registry.Document(
				"World.Random", ApiEntryKind::Property, "World.Random: Random",
				"The world's random generator (D-011): the only source of randomness of a simulation.",
				"local roll = world.Random:Int(1, 6)");
			registry.Document(
				"Random", ApiEntryKind::Type, "Random",
				"The world's deterministic random generator (PCG32), reached through world.Random; math.random draws "
				"from it too.",
				"local x = world.Random:Range(-1, 1)");
			registry.Document(
				"Random:Float", ApiEntryKind::Method, "Random:Float() -> number", "A float in [0, 1) (one draw).",
				"if world.Random:Float() < 0.1 then ... end");
			registry.Document(
				"Random:Range", ApiEntryKind::Method, "Random:Range(min: number, max: number) -> number",
				"A float in [min, max) (one draw).", "local angle = world.Random:Range(0, 2 * Math.Pi)");
			registry.Document(
				"Random:Int", ApiEntryKind::Method, "Random:Int(min: integer, max: integer) -> integer",
				"An integer in [min, max], both included.", "local roll = world.Random:Int(1, 6)");
			registry.Document(
				"Random:Bool", ApiEntryKind::Method, "Random:Bool(probability?: number) -> boolean",
				"True with the probability (default 0.5).", "if world.Random:Bool(0.25) then ... end");
			registry.Document(
				"Random:Gaussian", ApiEntryKind::Method, "Random:Gaussian(mean?: number, deviation?: number) -> number",
				"A normally distributed number (default mean 0, standard deviation 1).",
				"local spread = world.Random:Gaussian(0, 0.1)");
			registry.Document(
				"Random:InsideUnitSphere", ApiEntryKind::Method, "Random:InsideUnitSphere() -> Vec3",
				"A point uniformly distributed in the unit ball.",
				"local offset = world.Random:InsideUnitSphere() * 2");
		}
	}

	namespace Bindings
	{
		void RegisterWorldApi(ApiRegistry& registry)
		{
			registry.RegisterBinder("World", &BindWorld);
			DocumentWorld(registry);
		}
	}
}
