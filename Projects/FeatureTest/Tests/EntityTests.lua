Test("Entity: components are added, read and written through live views", { Tags = { "entity" }, Run = function(t)
	local e = t.World:Spawn("Probe", { Transform = { Translation = Vec3(1, 2, 3) } })
	local transform = e:Get("Transform")
	transform.Translation.y = 5
	t:ExpectEq(e:Get("Transform").Translation, Vec3(1, 5, 3))
	t:ExpectFalse(e:Has("Loot"))
	local loot = e:Add("Loot", { Item = "Wand", Mode = "Falling" })
	t:ExpectEq(loot.Mode, "Falling")
	loot.Scores[#loot.Scores + 1] = 7
	t:ExpectEq(#e:Get("Loot").Scores, 3)
	t:ExpectEq(e:Get("Loot").Tint, Color(1, 1, 1, 1))
	loot.Target = e
	t:ExpectEq(loot.Target, e)
	t:ExpectTrue(e:Remove("Loot"))
	t:ExpectError(function() return loot.Item end, "Loot")
	t:ExpectError(function() e:Get("Nothing") end, "Nothing")
end })

Test("Entity: hierarchy, names and enabled state", { Tags = { "entity" }, Run = function(t)
	local parent = t.World:Spawn("Parent", { Transform = { Translation = Vec3(10, 0, 0) } })
	local child = t.World:Spawn("Child", { Transform = { Translation = Vec3(0, 1, 0) }, Spin = {} })
	child:SetParent(parent, false)
	t:Tick()
	t:ExpectEq(child.Parent, parent)
	t:ExpectEq(parent:Children()[1], child)
	t:ExpectNear(child:WorldPosition(), Vec3(10, 1, 0))
	child.Name = "Renamed"
	t:ExpectEq(t.World:Find("Renamed"), child)
	parent:SetEnabled(false)
	local turns = child:Get("Spin").Turns
	t:Tick(3)
	t:ExpectEq(child:Get("Spin").Turns, turns, "disabled entities are not simulated")
	parent:Destroy()
	t:ExpectFalse(child:IsValid())
end })

Test("Entity: a scene chooses its anti-aliasing through RenderSettings", { Tags = { "entity" }, Run = function(t)
	local settings = t.World:Spawn("Settings", { RenderSettings = {} }):Get("RenderSettings")
	t:ExpectEq(settings.AntiAliasing, "SMAA")
	settings.AntiAliasing = "None"
	t:ExpectEq(settings.AntiAliasing, "None")
	settings.DebugView = "Edges"
	t:ExpectEq(settings.DebugView, "Edges")
	t:ExpectError(function() settings.AntiAliasing = "FXAA" end, "FXAA")
end })
