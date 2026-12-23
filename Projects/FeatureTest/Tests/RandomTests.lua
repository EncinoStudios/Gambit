local function Draw(random)
	return { random:Int(1, 1000000), random:Int(1, 1000000), random:Int(1, 1000000) }
end

local drawn

Test("Random: the world's generator follows the test's seed", { Tags = { "determinism" }, Seed = 42, Run = function(t)
	t:RecordReplay()
	drawn = Draw(t.World.Random)
	for _, value in ipairs(drawn) do
		t:Expect(value >= 1 and value <= 1000000, "in range")
	end
	for _ = 1, 10 do
		t.World:Spawn("r", { Transform = { Translation = t.World.Random:InsideUnitSphere() } })
		t:Tick()
	end
end })

Test("Random: math.random draws from the same generator", { Tags = { "determinism" }, Seed = 7, Run = function(t)
	math.randomseed(99)
	local first = { math.random(1, 100), math.random(1, 100) }
	math.randomseed(99)
	t:ExpectEq({ t.World.Random:Int(1, 100), t.World.Random:Int(1, 100) }, first)
	t:ExpectTrue(t.World.Random:Float() < 1)
	t:ExpectFalse(t.World.Random:Bool(0))
end })

Test("Random: every test starts from a fresh state", { Tags = { "determinism" }, Seed = 42, Run = function(t)
	t:ExpectEq(drawn, nil, "a test must not see what another one left")
	t:ExpectEq(t.World.Tick, 0)
	t:ExpectEq(t.World:Count("Transform"), 0)
end })
