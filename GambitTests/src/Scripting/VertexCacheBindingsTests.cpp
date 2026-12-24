#include "Renderer/VertexCacheTestSupport.h"
#include "Scripting/LuaTestFixture.h"

using namespace Gambit;
using namespace Gambit::Tests;

TEST_CASE("Scripting: scripts play, read and stop vertex caches")
{
	LuaTestFixture fixture;
	const std::vector<std::byte> file = MakeTestCache(4, 4, 2.0f);
	fixture.Write("Assets/Flag.gvcache", std::string_view(reinterpret_cast<const char*>(file.data()), file.size()));
	const LuaTestReport report = fixture.RunSource(R"lua(
Test("caches", { Run = function(t)
	local flag = t.World:Spawn("Flag")
	local path = "Assets/Flag.gvcache"
	t:ExpectNear(Animation.GetCacheDuration(path), 2.0, 1e-9)
	t:ExpectNear(Animation.GetCacheDuration(path, false), 1.5, 1e-9)

	Animation.PlayCache(flag, path)
	local cache = flag:Get("VertexCache")
	t:ExpectEq(cache.Time, 0)
	t:ExpectEq(cache.Loop, true)
	t:ExpectEq(cache.Playing, true)
	t:Tick(30)
	t:ExpectNear(flag:Get("VertexCache").Time, 0.5, 1e-6)

	-- Backwards starts at the end.
	Animation.PlayCache(flag, path, { Speed = -2, Loop = false })
	t:ExpectEq(flag:Get("VertexCache").Time, 1.5)
	Animation.PlayCache(flag, path, { Time = 1 })
	t:ExpectEq(flag:Get("VertexCache").Time, 1)

	t:ExpectError(function() Animation.PlayCache(flag, "Assets/Nothing.gvcache") end, "there is no asset")
	t:ExpectError(function() Animation.PlayCache(flag, path, { Sped = 1 }) end, "Sped")
	t:ExpectError(function() Animation.PlayCache(flag, path, { Speed = 0 / 0 }) end, "Speed")

	Animation.StopCache(flag)
	t:ExpectEq(flag:Has("VertexCache"), false)
	Animation.StopCache(flag)
end })
)lua");
	CHECK_MESSAGE(report.Succeeded(), FormatSummary(report));
}
