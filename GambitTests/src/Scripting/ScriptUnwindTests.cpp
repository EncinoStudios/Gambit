#include <doctest/doctest.h>

#include "Scripting/ScriptTestSupport.h"

#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <string>

// Lua is compiled as C++ (D-091): an error raised while a binding runs, or passing through it, unwinds its C++ frames.
// Built as C, Lua would longjmp over them and none of these destructors would run.

using namespace Gambit;
using namespace Gambit::Tests;

namespace
{
	// Counts the destruction of a binding's local.
	struct Sentinel
	{
		int& Destroyed;

		explicit Sentinel(int& destroyed)
			: Destroyed(destroyed)
		{}
		~Sentinel() { ++Destroyed; }
		Sentinel(const Sentinel&) = delete;
		Sentinel& operator=(const Sentinel&) = delete;
	};

	struct UnwindFixture : ScriptFixture
	{
		int Destroyed = 0;
		ApiRegistry Api;

		UnwindFixture()
		{
			Api.RegisterBinder("Unwind", [this](ScriptBindingContext& context) {
				// Calls `body` unprotected, so that whatever it raises passes through this frame.
				context.GetLua().set_function("Hold", [this](sol::this_state state, sol::object body) {
					const Sentinel sentinel(Destroyed);
					sol::stack::push(state, body);
					lua_call(state, 0, 0);
				});
				// Asks Lua for a table far above the memory limit: the allocator fails inside this frame.
				context.GetLua().set_function("Grow", [this](sol::this_state state) {
					const Sentinel sentinel(Destroyed);
					lua_createtable(state, 0, 1 << 22);
					lua_pop(state, 1);
				});
			});
			ScriptEngineSpecification specification = MakeSpecification();
			specification.Api = &Api;
			specification.Limits.MemoryBytes = 8 * 1024 * 1024;
			specification.Limits.InstructionsPerCall = 20'000'000;
			Create(std::move(specification));
		}

		~UnwindFixture() { Engine.reset(); } // its binder uses the members above
	};
}

TEST_CASE("Scripting: a Lua error passing through a binding destroys the binding's locals")
{
	UnwindFixture fixture;
	CHECK(Contains(fixture.EvalError("Hold(function() error('boom') end)"), "(evaluate):1: boom"));
	CHECK(fixture.Destroyed == 1);

	// Also when the script catches it, and through two bindings at once.
	CHECK(fixture.Eval("return pcall(Hold, function() Hold(function() error('boom') end) end)") == ScriptValue(false));
	CHECK(fixture.Destroyed == 3);
}

TEST_CASE("Scripting: the memory limit and the watchdog unwind the bindings they pass through")
{
	UnwindFixture fixture;
	CHECK(Contains(fixture.EvalError("Grow()"), "ran out of memory"));
	CHECK(fixture.Destroyed == 1);

	CHECK(Contains(
		fixture.EvalError("Hold(function() local t = {} for i = 1, 1e9 do t[i] = string.rep('x', 1000) .. i end end)"),
		"ran out of memory"));
	CHECK(fixture.Destroyed == 2);

	CHECK(Contains(fixture.EvalError("Hold(function() while true do end end)"), "instruction limit"));
	CHECK(fixture.Destroyed == 3);

	// The state is usable afterwards.
	CHECK(fixture.Eval("return 1 + 1") == ScriptValue(int64_t{ 2 }));
}

// sol2 words its type errors in a noexcept function, which must not fail for lack of memory: one that did would end the
// process here. Each round leaves a little more memory than the one before.
TEST_CASE("Scripting: a wrong argument is an error when hardly any memory is left")
{
	ScriptFixture fixture;
	ScriptEngineSpecification specification = fixture.MakeSpecification();
	specification.Limits.MemoryBytes = size_t{ 1 } << 20;
	fixture.Create(std::move(specification));
	CHECK(
		fixture.Eval(R"lua(
			local vector, other, dot = Vec3(1, 2, 3), Quat(), Vec3().Dot
			local hog, errors = nil, 0
			local function fill() while true do hog = { hog } end end
			for size = 40, 400, 8 do
				local spare = string.rep("x", size)
				pcall(fill)
				spare = nil
				if not pcall(dot, vector, other) then errors = errors + 1 end
				hog = nil
			end
			return errors)lua")
		== ScriptValue(int64_t{ 46 }));
}

// Lets the memory limit fail at many different allocations of binding-heavy code. An allocation failing inside a
// noexcept function would end the process here.
TEST_CASE(
	"Scripting: running out of memory anywhere in the bindings is an error, never a crash"
	* doctest::test_suite("slow"))
{
	constexpr std::string_view Script = R"lua(
Component("Bag", { Offset = Vec3(), Words = Array(String) })
function Work(world)
	for i = 1, 8 do
		local e = world:Spawn("Item" .. i, { Bag = { Words = { "word" .. i, "other" .. i } }, Transform = {} })
		e:Get("Bag").Offset.x = i
		e:Get("Transform").Translation = Vec3(i, 0, 0) * 2
	end
	local text = {}
	for e, bag, transform in world:Query("Bag", "Transform") do
		bag.Words[#bag.Words + 1] = tostring(e) .. tostring(transform.Translation) .. bag.Words[1]
		text[#text + 1] = e.Name .. e.UUID .. tostring(#e:Children()) .. tostring(e:WorldPosition())
	end
	return #text
end
)lua";

	size_t baseline = 0;
	{
		ScriptFixture fixture;
		baseline = fixture.Start(Script).GetMemoryUsage();
	}
	int failures = 0;
	int successes = 0;
	// From well below what the engine holds after loading (garbage included) to well above what the work needs.
	REQUIRE(baseline > 64 * 1024);
	for (size_t step = 0; step < 600; ++step)
	{
		ScriptFixture fixture;
		ScriptEngineSpecification specification = fixture.MakeSpecification();
		specification.Limits.MemoryBytes = baseline - 64 * 1024 + step * 320;
		// Creating the engine loads the engine library under the limit, so it can fail too.
		const Result<Ref<ScriptEngine>> created = ScriptEngine::Create(std::move(specification));
		if (!created)
		{
			REQUIRE_MESSAGE(Contains(created.GetError().Message, "out of memory"), created.GetError().Message);
			++failures;
			continue;
		}
		ScriptEngine& engine = **created;
		if (!engine.LoadScript("Scripts/Main.lua", Script))
		{
			++failures;
			continue;
		}
		engine.FinishLoading();
		const Result<ScriptValue> result = engine.Evaluate("return Work(...)");
		if (result)
		{
			++successes;
			continue;
		}
		++failures;
		REQUIRE_MESSAGE(Contains(result.GetError().Message, "out of memory"), result.GetError().Message);
	}
	// The limits of the sweep cross from too little to enough.
	CHECK(failures > 0);
	CHECK(successes > 0);
}
