#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Asset/AssetManager.h"
#include "Gambit/Asset/Prefab.h"
#include "Gambit/ECS/EventReflection.h"
#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/Renderer/MeshFactory.h"
#include "Gambit/Renderer/Texture.h"
#include "Gambit/Scripting/ScriptSystem.h"
#include "Gambit/Serialization/SceneSerializer.h"

#include <string>
#include <utility>
#include <vector>

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	enum class HitKind : uint8_t
	{
		Blunt,
		Sharp
	};

	// An engine event as a C++ module would declare it.
	struct HitEvent
	{
		UUID Target;
		float Force = 0.0f;
		HitKind Kind = HitKind::Blunt;
		std::vector<int32_t> Points;
		glm::vec3 Normal{ 0.0f };
	};

	void HashEvent(Hasher& hasher, const HitEvent& event)
	{
		HashEventFields(hasher, event.Target, event.Force, event.Kind, event.Points, event.Normal);
	}

	// A project with a prefab, a scene and a data table.
	struct ContentFixture : ScriptFixture
	{
		Ref<VFS> Shared = CreateRef<VFS>();
		Scope<AssetManager> Assets;
		UUID PrefabRoot;

		ContentFixture()
		{
			Types.RegisterEnum<HitKind>("HitKind").Value("Blunt", HitKind::Blunt).Value("Sharp", HitKind::Sharp);
			Types.RegisterStruct<HitEvent>("Hit")
				.Field("Target", &HitEvent::Target)
				.Field("Force", &HitEvent::Force)
				.Field("Kind", &HitEvent::Kind)
				.Field("Points", &HitEvent::Points)
				.Field("Normal", &HitEvent::Normal);
			RegisterWorldEvent<HitEvent>(Types);
			REQUIRE(Shared->Mount("", Files).HasValue());

			World source(Types);
			Entity crate = source.CreateEntity("Crate");
			crate.AddComponent<TransformComponent>().Translation = glm::vec3(1.0f, 0.0f, 0.0f);
			crate.AddComponent<HealthComponent>().Current = 7;
			Entity lid = source.CreateEntity("Lid");
			REQUIRE(source.SetParent(lid, crate).HasValue());
			const Result<Ref<Prefab>> prefab = PrefabUtils::CreateFromEntity(source, crate);
			REQUIRE(prefab.HasValue());
			REQUIRE(PrefabUtils::Save(Types, **prefab, *Shared, "Assets/Crate.gprefab").HasValue());

			World level(Types);
			level.CreateEntity("Door").AddComponent<TransformComponent>().Translation = glm::vec3(0.0f, 0.0f, 5.0f);
			level.CreateEntity("Key");
			REQUIRE(SceneSerializer::Save(level, SceneMetadata{ .Name = "Level2" }, *Shared, "Scenes/Level2.gscene")
			            .HasValue());

			Write(
				"Data/Weapons.csv",
				"Id,Damage:int,Weight:float,Magic:bool,Name:string,Icon:asset,Owner:entity\n"
				"Sword,12,2.5,false,Iron sword,0x0000000000000009,\n"
				"Wand,3,0.5,true,\"Wand, short\",,0x0000000000000001\n");

			Assets = CreateScope<AssetManager>(Shared, std::vector<std::string>{ "Assets", "Scenes", "Data" }, Types);
			Assets->Scan();
			REQUIRE(Assets->FindByPath("Assets/Crate.gprefab") != nullptr);
		}

		ScriptEngine& Start(std::string_view source)
		{
			ScriptEngineSpecification specification = MakeSpecification();
			specification.Assets = Assets.get();
			ScriptEngine& engine = Create(std::move(specification));
			const Result<void> loaded = engine.LoadScript("Scripts/Main.lua", source);
			REQUIRE_MESSAGE(loaded.HasValue(), (loaded ? "" : loaded.GetError().Message));
			engine.FinishLoading();
			REQUIRE(engine.AttachToWorld().HasValue());
			return engine;
		}

		~ContentFixture() { Engine.reset(); }
	};
}

TEST_CASE("Scripting: World:Instantiate copies a prefab with the options")
{
	ContentFixture fixture;
	fixture.Start("");
	Entity parent = fixture.Scene->CreateEntity("Room");

	CHECK(
		fixture.Eval("local world = ... local a = world:Instantiate('Assets/Crate.gprefab') "
	                 "return { a.Name, a:Get('Transform').Translation, a:Get('Health').Current, #a:Children() }")
		== fixture.Eval("return { 'Crate', Vec3(1, 0, 0), 7.0, 1 }"));

	// Every option at once, twice over: the Lua stack stays balanced.
	CHECK(fixture.Eval(R"lua(
local world = ...
local results = {}
for i = 1, 100 do
	local b = world:Instantiate("Assets/Crate.gprefab", { Position = Vec3(0, i, 0), Rotation = Quat.Euler(0, 1, 0),
		Scale = Vec3(2, 2, 2), Parent = world:Find("Room"), Name = "Big" })
	results = { b.Name, b.Parent.Name, b:Get("Transform").Translation.y, b:Get("Transform").Scale,
		b:Get("Transform").Rotation == Quat.Euler(0, 1, 0) }
end
return results
)lua") == fixture.Eval("return { 'Big', 'Room', 100.0, Vec3(2, 2, 2), true }"));
	CHECK(fixture.Scene->GetChildren(parent).size() == 100);

	const std::string handle = fixture.Assets->GetHandle("Assets/Crate.gprefab").ToString();
	CHECK(fixture.Eval("return (...):Instantiate('" + handle + "').Name") == ScriptValue(std::string("Crate")));

	const size_t count = fixture.Scene->GetEntityCount();
	const auto error = [&](std::string_view code) {
		return fixture.EvalError("local world = ... " + std::string(code));
	};
	CHECK(Contains(error("world:Instantiate('Assets/No.gprefab')"), "there is no asset 'Assets/No.gprefab'"));
	CHECK(Contains(error("world:Instantiate('Scenes/Level2.gscene')"), "is a Scene, not a Prefab"));
	CHECK(Contains(error("world:Instantiate('Assets/Crate.gprefab', { Positon = Vec3() })"), "'Positon' does not"));
	CHECK(Contains(error("world:Instantiate('Assets/Crate.gprefab', { Position = 5 })"), "'Position' does not fit"));
	CHECK(Contains(
		error("world:Instantiate('Assets/Crate.gprefab', 5)"), "argument 2 ('options') must be a table, got a number"));
	CHECK(Contains(error("world:Instantiate('Assets/Crate.gprefab', { Scale = Vec3(1/0, 1, 1) })"), "not finite"));
	CHECK(fixture.Scene->GetEntityCount() == count);
}

TEST_CASE("Scripting: World:LoadScene replaces the entities at the end of the tick's gameplay")
{
	ContentFixture fixture;
	REQUIRE(fixture.Scene->GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
	ScriptEngine& engine = fixture.Start(R"lua(
Component("Seen", { Before = Int(0), After = Int(0) })
System("Switch", {
	OnUpdate = function(world, dt)
		if world.Tick == 2 then
			world:LoadScene("Scenes/Level2.gscene")
			assert(world:Find("Old") ~= nil, "not yet")
		end
	end,
})
)lua");
	fixture.Scene->CreateEntity("Old");
	fixture.Tick();
	CHECK(fixture.Scene->FindEntityByName("Old"));
	CHECK(engine.GetLoadedScenes().empty());

	fixture.Tick();
	CHECK_FALSE(fixture.Scene->FindEntityByName("Old"));
	Entity door = fixture.Scene->FindEntityByName("Door");
	REQUIRE(door);
	CHECK(fixture.Scene->FindEntityByName("Key"));
	CHECK(fixture.Scene->GetEntityCount() == 2);
	CHECK(door.HasComponent<WorldTransformComponent>()); // the Transform phase of the same tick saw it
	CHECK(fixture.Scene->GetTick() == 2);
	REQUIRE(engine.GetLoadedScenes().size() == 1);
	CHECK(engine.GetLoadedScenes()[0] == "Scenes/Level2.gscene");

	// Loading the same scene again reuses its UUIDs.
	fixture.Eval("(...):LoadScene('Scenes/Level2.gscene')");
	fixture.Tick();
	CHECK(fixture.Scene->GetEntityCount() == 2);
	CHECK(engine.GetLoadedScenes().size() == 2);
	CHECK(engine.GetErrors().empty());

	CHECK(Contains(fixture.EvalError("(...):LoadScene('Assets/Crate.gprefab')"), "is a Prefab, not a Scene"));
}

TEST_CASE("Scripting: asset functions fail clearly without project assets")
{
	ScriptFixture fixture;
	fixture.Start("");
	CHECK(Contains(fixture.EvalError("(...):LoadScene('Scenes/Main.gscene')"), "the engine has no project assets"));
	CHECK(Contains(fixture.EvalError("return Data.Get('Data/A.csv', 'a')"), "the engine has no project assets"));
	CHECK(fixture.Eval("return Data.Has('Data/A.csv')") == ScriptValue(false));
}

TEST_CASE("Scripting: Data reads the rows of data tables, read-only")
{
	ContentFixture fixture;
	fixture.Start("");
	fixture.Eval("local world = ... world:Spawn('Owner')");
	CHECK(
		fixture.Eval(
			"local r = Data.Get('Data/Weapons.csv', 'Sword') "
			"return { r.Id, r.Damage, math.type(r.Damage), r.Weight, r.Magic, r.Name, r.Icon, r.Owner == nil }")
		== fixture.Eval("return { 'Sword', 12, 'integer', 2.5, false, 'Iron sword', '0x0000000000000009', true }"));
	CHECK(
		fixture.Eval("local r = Data.Get('Data/Weapons.csv', 'Wand') "
	                 "return { r.Name, r.Icon == nil, r.Owner.UUID, r.Owner:IsValid() }")
		== fixture.Eval("return { 'Wand, short', true, '0x0000000000000001', false }"));
	CHECK(
		Strings(fixture.Eval("local ids = {} for _, row in ipairs(Data.Rows('Data/Weapons.csv')) do "
	                         "ids[#ids + 1] = row.Id end return ids"))
		== std::vector<std::string>{ "Sword", "Wand" });
	CHECK(
		fixture.Eval("return { Data.Has('Data/Weapons.csv'), Data.Has('Data/Weapons.csv', 'Wand'), "
	                 "Data.Has('Data/Weapons.csv', 'Bow'), Data.Has('Data/Armor.csv'), "
	                 "Data.Get('Data/Weapons.csv', 'Bow') == nil }")
		== fixture.Eval("return { true, true, false, false, true }"));
	CHECK(
		fixture.Eval("return tostring(Data.Get('Data/Weapons.csv', 'Wand'))")
		== ScriptValue(std::string("DataRow(Wand)")));

	CHECK(Contains(
		fixture.EvalError("Data.Get('Data/Weapons.csv', 'Sword').Damage = 1"), "(evaluate):1: Data: the rows"));
	CHECK(Contains(fixture.EvalError("return Data.Get('Data/Weapons.csv', 'Sword').Dmg"), "no column 'Dmg'"));
	CHECK(Contains(fixture.EvalError("return Data.Rows('Data/Armor.csv')"), "there is no asset 'Data/Armor.csv'"));
}

TEST_CASE("Scripting: events reach the next tick as copies of plain data")
{
	ContentFixture fixture;
	fixture.Start(R"lua(
Component("Log", { Lines = Array(String) })
System("Emitter", {
	OnUpdate = function(world, dt)
		if world.Tick == 1 then
			local payload = { Amount = 1, At = Vec3(1, 2, 3), Who = world:Find("Listener"), Tags = { "a", "b" } }
			world:Emit("Damaged", payload)
			payload.Amount = 99 -- the event holds a copy
			world:Emit("Damaged", { Amount = 2 })
			world:Emit("Other", 5)
			world:Emit("Bare")
			assert(#world:Events("Damaged") == 0, "events are seen on the next tick")
		end
	end,
})
System("Listener", {
	Order = -1,
	OnUpdate = function(world, dt)
		local e, log = world:QueryFirst("Log")
		for _, event in ipairs(world:Events("Damaged")) do
			local extra = event.At and (tostring(event.At) .. event.Who.Name .. event.Tags[2]) or ""
			log.Lines[#log.Lines + 1] = world.Tick .. ":" .. event.Amount .. extra
			event.Amount = 0 -- a fresh copy each time
		end
		for _, value in ipairs(world:Events("Other")) do log.Lines[#log.Lines + 1] = "other " .. value end
		for _, value in ipairs(world:Events("Bare")) do log.Lines[#log.Lines + 1] = "bare " .. type(value) end
	end,
})
)lua");
	fixture.Eval("(...):Spawn('Listener', { Log = {} })");
	const uint64_t before = fixture.Scene->ComputeStateHash();
	fixture.Tick(3);
	CHECK(
		Strings(fixture.Eval("return { table.unpack((...):Find('Listener'):Get('Log').Lines) }"))
		== std::vector<std::string>{ "2:1Vec3(1, 2, 3)Listenerb", "2:2", "other 5", "bare table" });
	CHECK(fixture.Scene->ComputeStateHash() != before);
	CHECK(fixture.Engine->GetErrors().empty());

	CHECK(Contains(fixture.EvalError("(...):Emit('')"), "non-empty"));
	CHECK(Contains(fixture.EvalError("(...):Emit('F', { print })"), "the payload is not plain data"));
	CHECK(Contains(fixture.EvalError("(...):Emit('Hit', {})"), "only the engine emits"));
}

TEST_CASE("Scripting: engine events are read by their struct name")
{
	ContentFixture fixture;
	fixture.Start("");
	Entity target = fixture.Scene->CreateEntity("Target");
	fixture.Scene->Events<HitEvent>().Emit(
		HitEvent{ target.GetUUID(), 2.5f, HitKind::Sharp, { 3, 4 }, glm::vec3(0.0f, 1.0f, 0.0f) });
	fixture.Scene->Events<HitEvent>().Emit(HitEvent{});
	CHECK(fixture.Eval("return #(...):Events('Hit')") == ScriptValue(int64_t{ 0 }));
	fixture.Tick();

	CHECK(
		fixture.Eval("local hits = (...):Events('Hit') local a, b = hits[1], hits[2] return { #hits, a.Target.Name, "
	                 "a.Force, a.Kind, a.Points[1] + a.Points[2], a.Normal, b.Target == nil, b.Kind, #b.Points }")
		== fixture.Eval("return { 2, 'Target', 2.5, 'Sharp', 7, Vec3(0, 1, 0), true, 'Blunt', 0 }"));
}

TEST_CASE("Scripting: handles kept across ticks follow their entity or raise an error")
{
	ContentFixture fixture;
	// The script keeps handles of every kind in locals, which nothing refreshes, while the storage behind them moves.
	ScriptEngine& engine = fixture.Start(R"lua(
Component("Bag", { Offset = Vec3(), Words = Array(String), Points = Array(Vec3) })
local kept = {}
System("Keeper", {
	OnUpdate = function(world)
		if world.Tick == 1 then
			world:LoadScene("Scenes/Level2.gscene")
		elseif world.Tick == 2 then
			local door = world:Find("Door")
			local bag = door:Add("Bag", { Words = { "a", "b" }, Points = { Vec3(1, 1, 1), Vec3(2, 2, 2) } })
			kept = { Door = door, Bag = bag, Offset = bag.Offset, Words = bag.Words, Point = bag.Points[2],
				Place = door:Get("Transform").Translation }
			for i = 1, 5000 do world:Spawn("Filler", { Bag = {}, Transform = {} }) end -- the storage grows
		elseif world.Tick == 3 then
			assert(kept.Door:IsValid() and kept.Bag.Words[2] == "b" and kept.Point.x == 2 and kept.Place.z == 5)
			kept.Offset.x = 7
			assert(world:Find("Door"):Get("Bag").Offset.x == 7)
			for e in world:Query("Bag") do if e ~= kept.Door then e:Destroy() end end -- and shrinks
		elseif world.Tick == 4 then
			assert(kept.Bag.Words[1] == "a" and kept.Offset.x == 7)
			world:LoadScene("Scenes/Level2.gscene") -- the same UUIDs without a Bag
		elseif world.Tick == 5 then
			assert(kept.Door:IsValid() and kept.Place.z == 5 and not kept.Door:Has("Bag"))
			for _, use in ipairs({
				function() return kept.Bag.Offset end, function() kept.Bag.Offset = Vec3() end,
				function() return kept.Offset.x end, function() kept.Offset.x = 1 end,
				function() return kept.Words[1] end, function() kept.Words[1] = "c" end, function() return #kept.Words end,
				function() return kept.Point.x end, function() kept.Point.x = 1 end,
			}) do
				local ok, message = pcall(use)
				assert(not ok and message:find("no longer has a Bag component", 1, true), message)
			end
			kept.Door:Destroy()
		elseif world.Tick == 6 then
			assert(not kept.Door:IsValid())
			for _, use in ipairs({
				function() return kept.Door.Name end, function() kept.Door:Add("Bag") end,
				function() return kept.Bag.Offset end, function() return kept.Offset.x end,
				function() return #kept.Words end, function() kept.Place.x = 1 end,
			}) do
				local ok, message = pcall(use)
				assert(not ok and message:find("no longer exists", 1, true), message)
			end
		end
	end,
})
)lua");
	fixture.Tick(7);
	CHECK(engine.GetErrors().empty());
	CHECK(engine.GetLoadedScenes().size() == 2);
}

TEST_CASE("Scripting: a simulation that loads scenes and instantiates prefabs replays identically")
{
	ContentFixture fixture;
	const auto run = [&](uint64_t seed) {
		fixture.Engine.reset();
		fixture.Scene = CreateScope<World>(fixture.Types);
		fixture.Scene->SetSeed(seed);
		REQUIRE(fixture.Scene->GetScheduler().AddSystem(CreateScope<TransformSystem>()).HasValue());
		ScriptEngine& engine = fixture.Start(R"lua(
System("Director", {
	OnUpdate = function(world)
		if world.Tick % 20 == 1 then
			world:LoadScene("Scenes/Level2.gscene")
		else
			local crate = world:Instantiate("Assets/Crate.gprefab", { Position = world.Random:InsideUnitSphere() })
			world:Emit("Crate", { Entity = crate.UUID, Place = crate:Get("Transform").Translation })
		end
		-- The order in which a table with entities as keys is visited must not depend on their addresses.
		local crates = {}
		for e in world:Query("Health") do crates[e] = true end
		local order = 0
		for e in pairs(crates) do
			order = order + 1
			e:Get("Health").Current = order
			e:Get("Transform").Translation.y = math.random()
		end
		for _, event in ipairs(world:Events("Crate")) do
			local e = world:FindByUUID(event.Entity)
			if e ~= nil and world.Random:Bool(0.3) then e:Destroy() end
		end
	end,
})
)lua");
		std::vector<uint64_t> hashes;
		for (int tick = 0; tick < 100; ++tick)
		{
			fixture.Tick();
			hashes.push_back(fixture.Scene->ComputeStateHash());
		}
		CHECK(engine.GetErrors().empty());
		CHECK(engine.GetLoadedScenes().size() == 5);
		return hashes;
	};
	const std::vector<uint64_t> first = run(99);
	CHECK(first == run(99));
	CHECK(first != run(100));
}

TEST_CASE("Scripting: asset fields of components accept the listed types only")
{
	ContentFixture fixture;
	fixture.Start(R"lua(
Component("Look", { Shape = Asset("Mesh", "Model"), Skins = Array(Asset("Texture")) })
)lua");
	const std::string cube = MeshFactory::GetHandle(PrimitiveMesh::Cube).ToString();
	const std::string white = GetDefaultTextureHandle(DefaultTexture::White).ToString();
	const ComponentInfo* look = fixture.Types.FindComponent("Look");
	REQUIRE(look != nullptr);
	CHECK(look->FindField("Shape")->Attributes.AssetTypes == std::vector<std::string>{ "Mesh", "Model" });
	const auto run = [](const std::string& code) {
		return "local world = ... local e = world:Find('Looker') or world:Spawn('Looker', { Look = {} }) " + code;
	};

	CHECK(fixture.Eval(run("e:Get('Look').Shape = '" + cube + "' return e:Get('Look').Shape")) == ScriptValue(cube));
	CHECK(Contains(
		fixture.EvalError(run("e:Get('Look').Shape = '" + white + "'")),
		"Look.Shape: " + white + " is a Texture, not a Mesh or Model"));
	CHECK(Contains(fixture.EvalError(run("e:Get('Look').Skins = { '" + cube + "' }")), "is a Mesh, not a Texture"));
	CHECK(Contains(
		fixture.EvalError(run("world:Spawn('Other', { Look = { Shape = '" + white + "' } })")), "not a Mesh or Model"));
	// A handle nobody knows passes, as in a scene file.
	fixture.Eval(run("e:Get('Look').Shape = '0x00000000DEADBEEF'"));
}

TEST_CASE("Scripting: Asset() names one or more distinct asset types")
{
	ScriptFixture fixture;
	ScriptEngine& engine = fixture.Create();
	const ScopedLogCapture capture;
	const auto error = [&](std::string_view source) {
		const Result<void> loaded = engine.LoadScript("Scripts/Bad.lua", source);
		REQUIRE_FALSE(loaded.HasValue());
		return loaded.GetError().Message;
	};
	CHECK(Contains(error("local a = Asset()"), "name at least one asset type"));
	CHECK(Contains(error("local a = Asset('Mesh', 'Mesh')"), "listed twice"));
	CHECK(Contains(error("local a = Asset('Mesh', 'Nothing')"), "'Nothing' is not an asset type"));
	CHECK(Contains(error("local a = Asset(5)"), "Asset: argument 1 ('type') must be a string, got a number"));
}
