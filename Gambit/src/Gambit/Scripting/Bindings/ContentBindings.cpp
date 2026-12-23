#include "gbpch.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Asset/DataTable.h"
#include "Gambit/Asset/Prefab.h"
#include "Gambit/Asset/SceneAsset.h"
#include "Gambit/Core/Utf8.h"
#include "Gambit/ECS/Entity.h"
#include "Gambit/ECS/World.h"
#include "Gambit/Reflection/TypeRegistry.h"
#include "Gambit/Renderer/Model.h"
#include "Gambit/Renderer/ModelUtils.h"
#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/BindingSupport.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"

// What scripts do with the project's content and with events (D-041): World:Instantiate and World:LoadScene, the
// per-tick events (World:Emit and World:Events) and Data, the read-only view of data tables. Assets are loaded through
// the engine's AssetManager, synchronously, so a simulation behaves the same whether or not they were loaded before.

namespace Gambit
{
	namespace
	{
		using Bindings::ScriptWorld;

		// ---- World:Instantiate and World:LoadScene ----

		struct InstantiateArguments
		{
			Entity Parent;
			std::optional<glm::vec3> Position;
			std::optional<glm::quat> Rotation;
			std::optional<glm::vec3> Scale;
			std::optional<std::string> Name;
		};

		// The work of creating an entity of a prefab (CountScriptWork).
		constexpr uint64_t InstantiateWork = 400;

		glm::vec3 CheckFiniteOption(const ScriptVec3& value, std::string_view name)
		{
			const glm::vec3 vector = value.Get();
			if (!std::isfinite(vector.x) || !std::isfinite(vector.y) || !std::isfinite(vector.z))
			{
				ThrowScriptError("World:Instantiate: {} is not finite", name);
			}
			return vector;
		}

		InstantiateArguments ReadOptions(ScriptEngine& engine, const sol::object& options)
		{
			InstantiateArguments arguments;
			if (!options.valid())
			{
				return arguments;
			}
			if (options.get_type() != sol::type::table)
			{
				ThrowScriptError("World:Instantiate: the options must be a table or nil");
			}
			for (const auto& [key, value] : options.as<sol::table>())
			{
				const std::string name = key.get_type() == sol::type::string ? key.as<std::string>() : std::string();
				if (name == "Position" && value.template is<ScriptVec3>())
				{
					arguments.Position = CheckFiniteOption(value.template as<ScriptVec3&>(), name);
				}
				else if (name == "Scale" && value.template is<ScriptVec3>())
				{
					arguments.Scale = CheckFiniteOption(value.template as<ScriptVec3&>(), name);
				}
				else if (name == "Rotation" && value.template is<ScriptQuat>())
				{
					const glm::quat rotation = value.template as<ScriptQuat&>().Get();
					if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z)
					    || !std::isfinite(rotation.w))
					{
						ThrowScriptError("World:Instantiate: Rotation is not finite");
					}
					arguments.Rotation = rotation;
				}
				else if (name == "Parent" && value.template is<ScriptEntity>())
				{
					arguments.Parent = ResolveEntity(engine, value.template as<ScriptEntity&>());
				}
				else if (name == "Name" && value.get_type() == sol::type::string)
				{
					arguments.Name = value.template as<std::string>();
					if (arguments.Name->empty() || !IsValidUtf8(*arguments.Name))
					{
						ThrowScriptError("World:Instantiate: Name must be a non-empty UTF-8 string");
					}
				}
				else
				{
					ThrowScriptError(
						"World:Instantiate: the options are Position (Vec3), Rotation (Quat), Scale (Vec3), Parent "
						"(Entity) and Name (string); '{}' does not fit",
						name);
				}
			}
			return arguments;
		}

		// Whether `reference` (a path or a handle) names a model.
		bool IsModel(ScriptEngine& engine, std::string_view reference)
		{
			const AssetManager* assets = engine.GetSpecification().Assets;
			if (assets == nullptr)
			{
				return false;
			}
			const std::optional<UUID> id = UUID::Parse(reference);
			const AssetHandle handle = id.has_value() ? AssetHandle(*id) : assets->GetHandle(reference);
			return handle.IsValid() && assets->GetType(handle) == AssetType::Model;
		}

		Result<Entity> CreateInstance(ScriptEngine& engine, std::string_view reference, Entity parent)
		{
			World& world = *engine.GetWorld();
			if (IsModel(engine, reference))
			{
				const Ref<Model> model = RequireAsset<Model>(engine, reference, "World:Instantiate");
				CountScriptWork(engine, (model->GetNodes().size() + 1) * InstantiateWork);
				return ModelUtils::Instantiate(world, *model, parent);
			}
			const Ref<Prefab> prefab = RequireAsset<Prefab>(engine, reference, "World:Instantiate");
			CountScriptWork(engine, prefab->GetEntities().size() * InstantiateWork);
			engine.ReportDataLoss(prefab->GetPath(), prefab->GetLoadWarnings());
			return PrefabUtils::Instantiate(world, *prefab, parent);
		}

		sol::object
		Instantiate(const ScriptWorld& self, std::string_view asset, sol::object options, sol::this_state lua)
		{
			ScriptEngine& engine = *self.Engine;
			const InstantiateArguments arguments = ReadOptions(engine, options);
			const Result<Entity> created = CreateInstance(engine, asset, arguments.Parent);
			if (!created)
			{
				ThrowScriptError("World:Instantiate: {}", created.GetError().Message);
			}
			Entity root = *created;
			if (arguments.Position.has_value() || arguments.Rotation.has_value() || arguments.Scale.has_value())
			{
				if (!root.HasComponent<TransformComponent>())
				{
					root.AddComponent<TransformComponent>();
				}
				TransformComponent& transform = root.GetComponent<TransformComponent>();
				transform.Translation = arguments.Position.value_or(transform.Translation);
				transform.Rotation = arguments.Rotation.value_or(transform.Rotation);
				transform.Scale = arguments.Scale.value_or(transform.Scale);
			}
			if (arguments.Name.has_value())
			{
				root.SetName(*arguments.Name);
			}
			return MakeEntityObject(lua, engine, root.GetUUID());
		}

		void LoadScene(const ScriptWorld& self, std::string_view scene)
		{
			ScriptEngine& engine = *self.Engine;
			const Ref<SceneAsset> asset = RequireAsset<SceneAsset>(engine, scene, "World:LoadScene");
			engine.ReportDataLoss(asset->GetPath(), asset->GetLoadWarnings());
			engine.RequestSceneLoad(asset, std::string(asset->GetPath()));
		}

		// ---- Events ----

		void Emit(const ScriptWorld& self, std::string_view name, sol::object payload, sol::this_state lua)
		{
			ScriptEngine& engine = *self.Engine;
			if (name.empty() || !IsValidUtf8(name))
			{
				ThrowScriptError("World:Emit: the event name must be a non-empty UTF-8 string");
			}
			if (engine.GetTypeRegistry().FindEvent(name) != nullptr)
			{
				ThrowScriptError("World:Emit: '{}' is an event of the engine, which only the engine emits", name);
			}
			ScriptValue value = ScriptTable{};
			if (payload.valid())
			{
				payload.push(lua.lua_state());
				Result<ScriptValue> read = Bindings::ReadScriptValue(lua, -1);
				lua_pop(lua.lua_state(), 1);
				if (!read)
				{
					ThrowScriptError("World:Emit: the payload is not plain data: {}", read.GetError().Message);
				}
				value = std::move(*read);
			}
			engine.GetWorld()->Events<ScriptEvent>().Emit(ScriptEvent{ std::string(name), std::move(value) });
		}

		// A reflected event field as plain data.
		ScriptValue ToScriptValue(const FieldValue& value, const FieldInfo& field);

		ScriptValue ToScriptStruct(const StructValue& value, const StructInfo& info)
		{
			ScriptTable table;
			for (size_t index = 0; index < info.GetFields().size(); ++index)
			{
				const FieldInfo& field = info.GetFields()[index];
				ScriptValue member = ToScriptValue(value.Values[index], field);
				if (!member.IsNil())
				{
					table.push_back(ScriptTableEntry{ ScriptValue(field.Name), std::move(member) });
				}
			}
			std::ranges::sort(table, ScriptValue::CompareKeys, &ScriptTableEntry::Key);
			return table;
		}

		ScriptValue ToScriptScalar(const FieldValue& value, FieldType type, const FieldAttributes& attributes)
		{
			switch (type)
			{
				case FieldType::Bool:
					return *std::get_if<bool>(&value);
				case FieldType::Int32:
					return static_cast<int64_t>(*std::get_if<int32_t>(&value));
				case FieldType::UInt32:
					return static_cast<int64_t>(*std::get_if<uint32_t>(&value));
				case FieldType::Int64:
					return *std::get_if<int64_t>(&value);
				case FieldType::UInt64:
				{
					const uint64_t stored = *std::get_if<uint64_t>(&value);
					return stored <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())
						? ScriptValue(static_cast<int64_t>(stored))
						: ScriptValue(static_cast<double>(stored));
				}
				case FieldType::Float:
					return static_cast<double>(*std::get_if<float>(&value));
				case FieldType::Double:
					return *std::get_if<double>(&value);
				case FieldType::Vec2:
					return *std::get_if<glm::vec2>(&value);
				case FieldType::Vec3:
					return *std::get_if<glm::vec3>(&value);
				case FieldType::Vec4:
					return *std::get_if<glm::vec4>(&value);
				case FieldType::Quat:
					return *std::get_if<glm::quat>(&value);
				case FieldType::Color3:
					return ScriptColorValue{ glm::vec4(*std::get_if<glm::vec3>(&value), 1.0f) };
				case FieldType::Color4:
					return ScriptColorValue{ *std::get_if<glm::vec4>(&value) };
				case FieldType::String:
					return *std::get_if<std::string>(&value);
				case FieldType::Entity:
				{
					const UUID id = *std::get_if<UUID>(&value);
					return id.IsValid() ? ScriptValue(ScriptEntityValue{ id }) : ScriptValue();
				}
				case FieldType::AssetHandle:
				{
					const UUID id = *std::get_if<UUID>(&value);
					return id.IsValid() ? ScriptValue(id.ToString()) : ScriptValue();
				}
				case FieldType::UUID:
					return std::get_if<UUID>(&value)->ToString();
				case FieldType::Enum:
				{
					const int64_t stored = *std::get_if<int64_t>(&value);
					const std::string_view name =
						attributes.Enum != nullptr ? attributes.Enum->FindName(stored) : std::string_view();
					return name.empty() ? ScriptValue(stored) : ScriptValue(std::string(name));
				}
				case FieldType::Struct:
					return ToScriptStruct(*std::get_if<StructValue>(&value), *attributes.Struct);
				case FieldType::Array:
				case FieldType::None:
					break;
			}
			return {};
		}

		ScriptValue ToScriptValue(const FieldValue& value, const FieldInfo& field)
		{
			if (field.Type != FieldType::Array)
			{
				return ToScriptScalar(value, field.Type, field.Attributes);
			}
			return std::visit(
				[&]<typename T>(const T& stored) -> ScriptValue {
					ScriptTable table;
					if constexpr (Internal::IsStdVector<T>)
					{
						for (size_t index = 0; index < stored.size(); ++index)
						{
							const FieldValue element{ static_cast<typename T::value_type>(stored[index]) };
							table.push_back(
								ScriptTableEntry{ ScriptValue(static_cast<int64_t>(index + 1)),
						                          ToScriptScalar(element, field.ElementType, field.Attributes) });
						}
					}
					return table;
				},
				value);
		}

		// The work of converting an event of the engine to Lua, beyond what Lua allocates (CountScriptWork).
		constexpr uint64_t EventWork = 50;

		sol::table Events(const ScriptWorld& self, std::string_view name, sol::this_state lua)
		{
			ScriptEngine& engine = *self.Engine;
			World& world = *engine.GetWorld();
			lua_State* state = lua.lua_state();
			lua_newtable(state);
			lua_Integer count = 0;
			const auto append = [&](const ScriptValue& payload) {
				Bindings::PushScriptValue(state, payload);
				lua_rawseti(state, -2, ++count);
			};
			if (const EventInfo* info = engine.GetTypeRegistry().FindEvent(name); info != nullptr)
			{
				const std::vector<StructValue> events = info->Read(world);
				CountScriptWork(engine, events.size() * EventWork);
				for (const StructValue& event : events)
				{
					append(ToScriptStruct(event, *info->Struct));
				}
			}
			else
			{
				const std::span<const ScriptEvent> events = world.Events<ScriptEvent>().View();
				CountScriptWork(engine, events.size());
				for (const ScriptEvent& event : events)
				{
					if (event.Name == name)
					{
						append(event.Payload);
					}
				}
			}
			return sol::stack::pop<sol::table>(state);
		}

		// ---- Data ----

		// A row of a data table: a snapshot (the table object is kept alive) that cannot be written.
		struct ScriptDataRow
		{
			Ref<const DataTable> Table;
			size_t Index = 0;
		};

		sol::object MakeCell(sol::state_view lua, ScriptEngine& engine, const FieldValue& value, DataColumnType type)
		{
			switch (type)
			{
				case DataColumnType::Int:
					return sol::make_object(lua, *std::get_if<int64_t>(&value));
				case DataColumnType::Float:
					return sol::make_object(lua, *std::get_if<double>(&value));
				case DataColumnType::Bool:
					return sol::make_object(lua, *std::get_if<bool>(&value));
				case DataColumnType::String:
					return sol::make_object(lua, *std::get_if<std::string>(&value));
				case DataColumnType::Asset:
				{
					const UUID id = *std::get_if<UUID>(&value);
					return id.IsValid() ? sol::make_object(lua, id.ToString()) : sol::make_object(lua, sol::lua_nil);
				}
				case DataColumnType::Entity:
				{
					const UUID id = *std::get_if<UUID>(&value);
					return id.IsValid() && engine.GetWorld() != nullptr ? MakeEntityObject(lua, engine, id)
																		: sol::make_object(lua, sol::lua_nil);
				}
			}
			ThrowScriptError("Data: a column of an unknown type");
		}

		sol::object MakeRow(sol::state_view lua, const Ref<const DataTable>& table, size_t index)
		{
			return sol::make_object(lua, ScriptDataRow{ table, index });
		}

		void BindContent(ScriptBindingContext& context)
		{
			sol::state_view& lua = context.GetLua();
			ScriptEngine* engine = &context.GetEngine();

			sol::usertype<ScriptWorld> world = lua["World"];
			world["Instantiate"] = &Instantiate;
			world["LoadScene"] = &LoadScene;
			world["Emit"] = &Emit;
			world["Events"] = &Events;

			sol::usertype<ScriptDataRow> row = lua.new_usertype<ScriptDataRow>("DataRow", sol::no_constructor);
			row[sol::meta_function::index] =
				[engine](const ScriptDataRow& self, sol::stack_object key, sol::this_state state) {
					if (key.get_type() != sol::type::string)
					{
						ThrowScriptError("Data: the columns of a row are named by strings");
					}
					const std::string_view name = key.as<std::string_view>();
					const std::optional<size_t> column = self.Table->FindColumnIndex(name);
					if (!column.has_value())
					{
						ThrowScriptError("Data: the table has no column '{}'", name);
					}
					return MakeCell(
						state, *engine, self.Table->GetRows()[self.Index].Values[*column],
						self.Table->GetColumns()[*column].Type);
				};
			row[sol::meta_function::new_index] = [](const ScriptDataRow&, sol::stack_object, sol::stack_object) {
				ThrowScriptError("Data: the rows of a data table are read-only");
			};
			row[sol::meta_function::to_string] = [](const ScriptDataRow& self) {
				return std::format("DataRow({})", self.Table->GetRows()[self.Index].Id);
			};
			lua.globals()["DataRow"] = sol::lua_nil;

			sol::table data = lua.create_table();
			context.GetGlobals()["Data"] = data;
			data["Get"] = [engine](std::string_view table, std::string_view id, sol::this_state state) -> sol::object {
				const Ref<const DataTable> asset = RequireAsset<DataTable>(*engine, table, "Data.Get");
				const std::optional<size_t> index = asset->FindRowIndex(id);
				return index.has_value() ? MakeRow(state, asset, *index) : sol::make_object(state, sol::lua_nil);
			};
			data["Rows"] = [engine](std::string_view table, sol::this_state state) {
				const Ref<const DataTable> asset = RequireAsset<DataTable>(*engine, table, "Data.Rows");
				sol::state_view view(state);
				sol::table rows = view.create_table(static_cast<int>(asset->GetRowCount()), 0);
				for (size_t index = 0; index < asset->GetRowCount(); ++index)
				{
					rows[index + 1] = MakeRow(view, asset, index);
				}
				return rows;
			};
			data["Has"] = [engine](std::string_view table, sol::object id) {
				const std::optional<std::string> row =
					GetOptionalArgument<std::string>(id, "Data.Has: row", "a string");
				const AssetManager* assets = engine->GetSpecification().Assets;
				const std::optional<UUID> handle = UUID::Parse(table);
				const bool exists = assets != nullptr
					&& assets->GetType(handle ? AssetHandle(*handle) : assets->GetHandle(table))
						== AssetType::DataTable;
				if (!exists || !row.has_value())
				{
					return exists;
				}
				return RequireAsset<DataTable>(*engine, table, "Data.Has")->HasRow(*row);
			};
		}

		void DocumentContent(ApiRegistry& registry)
		{
			registry.Document(
				"World:Instantiate", ApiEntryKind::Method,
				"World:Instantiate(asset: string, options?: { Position?: Vec3, Rotation?: Quat, Scale?: Vec3, "
				"Parent?: Entity, Name?: string }) -> Entity",
				"Creates a copy of the prefab or model (its path or handle) at once and returns its root. Position, "
				"Rotation "
				"and "
				"Scale replace those of the root's local transform.",
				"local crate = world:Instantiate(\"Assets/Crate.gprefab\", { Position = Vec3(0, 1, 0) })");
			registry.Document(
				"World:LoadScene", ApiEntryKind::Method, "World:LoadScene(scene: string)",
				"Replaces the world's entities with those of the scene at the end of this tick's gameplay phases. The "
				"systems, the tick, the time and the random generator go on; OnCreate does not run again.",
				"world:LoadScene(\"Scenes/Level2.gscene\")");
			registry.Document(
				"World:Emit", ApiEntryKind::Method, "World:Emit(event: string, payload?: any)",
				"Emits an event that World:Events returns on the next tick. The payload is copied as plain data "
				"(booleans, numbers, strings, math values, entities and tables of these); nil becomes an empty table.",
				"world:Emit(\"Damaged\", { Target = entity, Amount = 5 })");
			registry.Document(
				"World:Events", ApiEntryKind::Method, "World:Events(event: string) -> any[]",
				"The payloads of the previous tick's events of this name, in emission order: a fresh copy. Engine "
				"events (of physics, animation, ...) are read the same way.",
				"for _, hit in ipairs(world:Events(\"Damaged\")) do ... end");
			registry.Document(
				"Data", ApiEntryKind::Table, "Data",
				"Read-only access to the project's data tables (CSV assets), by path or handle.",
				"local sword = Data.Get(\"Data/Weapons.csv\", \"Sword\")");
			registry.Document(
				"Data.Get", ApiEntryKind::Function, "Data.Get(table: string, row: string) -> DataRow?",
				"The row with this id, nil when there is none.",
				"local damage = Data.Get(\"Data/Weapons.csv\", \"Sword\").Damage");
			registry.Document(
				"Data.Rows", ApiEntryKind::Function, "Data.Rows(table: string) -> DataRow[]",
				"Every row, in file order.", "for _, weapon in ipairs(Data.Rows(\"Data/Weapons.csv\")) do ... end");
			registry.Document(
				"Data.Has", ApiEntryKind::Function, "Data.Has(table: string, row?: string) -> boolean",
				"Whether the table exists and, with a row id, whether it has that row.",
				"if Data.Has(\"Data/Weapons.csv\", id) then ... end");
			registry
				.Document(
					"DataRow", ApiEntryKind::Type, "DataRow",
					"A row of a data table: its cells by column name (row.Damage). Integers, numbers, booleans and "
					"strings "
					"as they are, asset columns as handle strings, entity columns as entities; empty handles and UUIDs "
					"are "
					"nil. Read-only.",
					"print(row.Name)")
				.Annotations = { "field [string] any" };
		}
	}

	Ref<Asset> RequireAsset(ScriptEngine& engine, AssetType type, std::string_view reference, std::string_view function)
	{
		AssetManager* assets = engine.GetSpecification().Assets;
		if (assets == nullptr)
		{
			ThrowScriptError("{}: the engine has no project assets", function);
		}
		CountScriptWork(engine, reference.size());
		const std::optional<UUID> id = UUID::Parse(reference);
		const AssetHandle handle = id.has_value() ? AssetHandle(*id) : assets->GetHandle(reference);
		if (!handle.IsValid() || assets->GetType(handle) == AssetType::None)
		{
			ThrowScriptError("{}: there is no asset '{}'", function, reference);
		}
		Result<Ref<Asset>> asset = assets->LoadAsset(handle);
		if (!asset)
		{
			ThrowScriptError("{}: cannot load '{}': {}", function, reference, asset.GetError().Message);
		}
		if ((*asset)->GetType() != type)
		{
			ThrowScriptError(
				"{}: '{}' is a {}, not a {}", function, reference, ToString((*asset)->GetType()), ToString(type));
		}
		return std::move(*asset);
	}

	namespace Bindings
	{
		void RegisterContentApi(ApiRegistry& registry)
		{
			registry.RegisterBinder("Content", &BindContent);
			DocumentContent(registry);
		}
	}
}
