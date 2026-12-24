-- Baked cloth as a game uses it (docs/guides/Animation.md): the flag and the cape in Assets/Cloth, meshes of
-- tools/gen_cloth_meshes.py and the caches that `gambit cloth.bake` made of them (the arguments are in
-- GambitTests/src/Automation/ClothCommandsTests.cpp).

local function hang(t, name)
	t.World:Instantiate("Assets/Cloth/" .. name .. ".gltf", {})
	return t.World:Find(name)
end

Test("Cloth: a flag plays its baked cache and loops", { Tags = { "animation" },
	Run = function(t)
		local flag = hang(t, "Flag")
		local cache = "Assets/Cloth/Flag.gvcache"
		t:ExpectNear(Animation.GetCacheDuration(cache), 2, 0.0001)
		Animation.PlayCache(flag, cache)
		t:Tick(30)
		t:ExpectNear(flag:Get("VertexCache").Time, 0.5, 0.0001)
		t:Tick(120)
		t:ExpectNear(flag:Get("VertexCache").Time, 0.5, 0.0001)
	end })

Test("Cloth: two capes play at their own times", { Tags = { "animation" },
	Run = function(t)
		local first = hang(t, "Cape")
		local second = t.World:Spawn("Second")
		second:Add("MeshRenderer", { Mesh = first:Get("MeshRenderer").Mesh })
		Animation.PlayCache(first, "Assets/Cloth/Cape.gvcache")
		Animation.PlayCache(second, "Assets/Cloth/Cape.gvcache", { Time = 1, Speed = 0.5 })
		t:Tick(60)
		t:ExpectNear(first:Get("VertexCache").Time, 1, 0.0001)
		t:ExpectNear(second:Get("VertexCache").Time, 1.5, 0.0001)
		Animation.StopCache(second)
		t:Expect(not second:Has("VertexCache"), "the component is gone")
	end })
