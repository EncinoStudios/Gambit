#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"
#include "TestSupport.h"

#include "Gambit/Renderer/DebugDraw.h"
#include "Gambit/Renderer/Systems/RenderExtractionSystem.h"

using namespace Gambit;
using namespace Gambit::Tests;

TEST_CASE("Scripting: Log writes to the log at its level with the location")
{
	ScriptFixture fixture;
	const ScopedLogCapture capture;
	fixture.Create();
	fixture.Eval("Log.Info('score', 3) Log.Warn('low') Log.Error('gone', Vec2(1, 2))");
	CHECK(capture.Contains(LogLevel::Info, "(evaluate):1: score\t3"));
	CHECK(capture.Contains(LogLevel::Warn, "(evaluate):1: low"));
	CHECK(capture.Contains(LogLevel::Error, "(evaluate):1: gone\tVec2(1, 2)"));
}

TEST_CASE("Scripting: Debug shapes are queued and expire with the ticks")
{
	ScriptFixture fixture;
	ScriptEngine& engine = fixture.Start("");
	const DebugDrawList& list = engine.GetDebugDraw();
	fixture.Eval("Debug.DrawLine(Vec3(1, 0, 0), Vec3(0, 1, 0), Color(1, 0, 0))");
	REQUIRE(list.GetLineCount() == 1);
	CHECK(list.GetLines()[0].Start == glm::vec3(1.0f, 0.0f, 0.0f));
	CHECK(list.GetLines()[0].End == glm::vec3(0.0f, 1.0f, 0.0f));
	CHECK(list.GetLines()[0].Color == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
	fixture.Eval("Debug.DrawBox(Vec3(), Vec3(1, 2, 3), nil, 0.04, Quat.Euler(0, 1, 0))");
	CHECK(list.GetLineCount() == 13); // the line and the twelve edges
	fixture.Eval("Debug.DrawSphere(Vec3(0, 2, 0), 0.5, nil, 10)");
	CHECK(list.GetLineCount() == 13 + 3 * 32); // three circles

	fixture.Tick(); // the line, without a duration, lasted until now
	CHECK(list.GetLineCount() == 12 + 3 * 32);
	fixture.Tick(2); // 0.04 s are over
	CHECK(list.GetLineCount() == 3 * 32);
	// Edit ticks let shapes expire too.
	fixture.Scene->Tick(TimeStep(11.0f), SimulationMode::Edit);
	CHECK(list.IsEmpty());

	CHECK(Contains(fixture.EvalError("Debug.DrawSphere(Vec3(), -1)"), "the radius must be zero or more"));
	CHECK(Contains(fixture.EvalError("Debug.DrawLine(Vec3(), Vec3(0 / 0, 0, 0))"), "not finite"));
	CHECK(Contains(fixture.EvalError("Debug.DrawLine(Vec3(), Vec3(), 'red')"), "expected a Color or nil"));
	CHECK(Contains(fixture.EvalError("Debug.DrawLine(Vec3(), Vec3(), nil, -1)"), "zero or more seconds"));
}

TEST_CASE("Scripting: Debug draws into the renderer's list when the world has one")
{
	ScriptFixture fixture;
	REQUIRE(fixture.Scene->GetScheduler().AddSystem(CreateScope<RenderExtractionSystem>()).HasValue());
	ScriptEngine& engine = fixture.Start(R"lua(
System("Drawer", { OnUpdate = function(world, dt) Debug.DrawLine(Vec3(), Vec3(world.Tick, 0, 0)) end })
)lua");
	RenderExtractionSystem* extraction = RenderExtractionSystem::Find(*fixture.Scene);
	REQUIRE(extraction != nullptr);
	CHECK(&engine.GetDebugDraw() == &extraction->GetDebugDraw());

	fixture.Tick(2);
	// The extraction took the line of the latest tick, once.
	REQUIRE(extraction->GetRenderScene().DebugLines.size() == 1);
	CHECK(extraction->GetRenderScene().DebugLines[0].End.x == 2.0f);
}
