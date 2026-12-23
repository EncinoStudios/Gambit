#include "Scripting/ScriptTestSupport.h"

#include "Gambit/ECS/Systems/TransformSystem.h"
#include "Gambit/Physics/Components/PhysicsComponents.h"
#include "Gambit/Physics/PhysicsSystem.h"
#include "TestSupport.h"

using namespace Gambit;
using namespace Gambit::Tests;

// What Projects/FeatureTest/Tests/Physics.lua cannot see from inside a test: the watchdog, a world without physics, and
// the bodies of a scene that a script loads.

namespace
{
	void Attach(ScriptFixture& fixture)
	{
		REQUIRE(fixture.Scene->GetScheduler().AddSystem(CreateScope<TransformSystem>()));
		REQUIRE(AttachPhysics(*fixture.Scene, {}));
		Entity floor = fixture.Scene->CreateEntity("Floor");
		floor.AddComponent<TransformComponent>().Translation = { 0.0f, -0.5f, 0.0f };
		floor.AddComponent<BoxColliderComponent>().HalfExtents = { 5.0f, 0.5f, 5.0f };
	}
}

TEST_CASE("Physics: a script that queries without end is stopped by the watchdog")
{
	ScriptFixture fixture;
	Attach(fixture);
	ScriptEngine& engine = fixture.Start(R"(
		System("Spam", { OnUpdate = function()
			while true do
				Physics.Raycast(Vec3(0, 5, 0), Vec3(0, -1, 0))
			end
		end })
	)");
	const ScopedLogCapture capture;
	fixture.Tick(2);
	REQUIRE_FALSE(engine.GetErrors().empty());
	CHECK(engine.GetErrors().front().Message.find("instruction limit") != std::string::npos);
}

TEST_CASE("Physics: scripts of a world without physics are told so")
{
	ScriptFixture fixture;
	ScriptEngine& engine = fixture.Start(R"(
		System("Ask", { OnUpdate = function()
			Physics.Raycast(Vec3(0, 5, 0), Vec3(0, -1, 0))
		end })
	)");
	const ScopedLogCapture capture;
	fixture.Tick();
	REQUIRE_FALSE(engine.GetErrors().empty());
	CHECK(engine.GetErrors().front().Message.find("Physics.Raycast: this world has no physics") != std::string::npos);
}
