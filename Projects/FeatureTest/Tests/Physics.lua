-- The physics API and behaviour as a game sees it (docs/guides/Physics.md). Scenes/Physics.gscene has a floor, three
-- stacked crates, three stairs in front of a character, a ball and a sensor (Gate) in the ball's way.

local Down = Vec3(0, -1, 0)

local function floor(world)
	return world:Spawn("Floor", {
		Transform = { Translation = Vec3(0, -0.5, 0) },
		BoxCollider = { HalfExtents = Vec3(20, 0.5, 20) },
		RigidBody = { Type = "Static" },
	})
end

local function ball(world, position, components)
	components = components or {}
	components.Transform = { Translation = position }
	components.SphereCollider = { Radius = 0.5 }
	components.RigidBody = components.RigidBody or {}
	return world:Spawn("Ball", components)
end

-- Ticks until `condition` sees an event of the given name; returns the event.
local function waitForEvent(t, name, condition, maxTicks)
	local found
	t:WaitUntil(function()
		for _, event in ipairs(t.World:Events(name)) do
			if not condition or condition(event) then
				found = event
			end
		end
		return found ~= nil
	end, maxTicks)
	return found
end

Test("Physics: the level answers rays on the first tick", { Scene = "Scenes/Physics.gscene", Tags = { "physics" },
	Run = function(t)
		local hit = Physics.Raycast(Vec3(-8, 10, 0), Down)
		t:ExpectEq(hit.Entity, t.World:Find("Ground"))
		t:ExpectNear(hit.Distance, 10, 0.001)
		t:ExpectNear(hit.Normal, Vec3(0, 1, 0), 0.001)
		t:ExpectNear(hit.Point, Vec3(-8, 0, 0), 0.001)
		t:ExpectEq(Physics.Raycast(Vec3(-8, 10, 0), Down, 5), nil)
	end })

Test("Physics: the stack stands and falls asleep", { Scene = "Scenes/Physics.gscene", Tags = { "physics" },
	Run = function(t)
		t:Tick(120)
		for i = 1, 3 do
			local crate = t.World:Find("Crate" .. i)
			t:ExpectNear(crate:Get("Transform").Translation, Vec3(0, i - 0.5, 0), 0.05)
		end
		local hits = Physics.RaycastAll(Vec3(0, 10, 0), Down)
		t:ExpectEq(#hits, 4)
		t:ExpectEq(hits[1].Entity, t.World:Find("Crate3"))
		t:ExpectEq(hits[4].Entity, t.World:Find("Ground"))
	end })

Test("Physics: a kicked ball rolls through the sensor", { Scene = "Scenes/Physics.gscene", Tags = { "physics" },
	Run = function(t)
		local kicked, gate = t.World:Find("Ball"), t.World:Find("Gate")
		Physics.SetVelocity(kicked, Vec3(6, 0, 0))
		local enter = waitForEvent(t, "TriggerEnter", nil, 120)
		t:ExpectEq(enter.EntityA, gate)
		t:ExpectEq(enter.EntityB, kicked)
		local leave = waitForEvent(t, "TriggerExit", nil, 120)
		t:ExpectEq(leave.EntityB, kicked)
		t:ExpectTrue(kicked:Get("Transform").Translation.x > 6.5, "nothing stopped it")
	end })

Test("Physics: the character walks up the stairs", { Scene = "Scenes/Physics.gscene", Tags = { "physics" },
	Run = function(t)
		local hero = t.World:Find("Hero")
		t:Tick(10)
		t:ExpectTrue(hero:Get("CharacterController").IsGrounded)
		Physics.MoveCharacter(hero, Vec3(2, 0, 0))
		t:Tick(145)
		local position = hero:Get("Transform").Translation
		t:ExpectNear(position.y, 0.75 + 0.9, 0.06)
		t:ExpectEq(hero:Get("CharacterController").GroundEntity, t.World:Find("Stair3"))
		local linear = Physics.GetVelocity(hero)
		t:ExpectNear(linear.x, 2, 0.1)
	end })

Test("Physics: a fall ends in a collision event with an impulse", { Tags = { "physics" }, Run = function(t)
	local ground = floor(t.World)
	local dropped = ball(t.World, Vec3(0, 3, 0), { RigidBody = { Mass = 2, LinearDamping = 0 } })
	local hit = waitForEvent(t, "CollisionEnter", nil, 120)
	t:ExpectTrue(hit.EntityA == ground and hit.EntityB == dropped or hit.EntityA == dropped and hit.EntityB == ground)
	t:ExpectNear(math.abs(hit.Normal.y), 1, 0.001)
	-- 2 kg after 2.5 m of fall: about 14 N s.
	t:ExpectNear(hit.Impulse, 14, 2)
end })

Test("Physics: forces, impulses and gravity", { Tags = { "physics" }, Run = function(t)
	Physics.SetGravity(Vec3(0, 0, 0))
	t:ExpectEq(Physics.GetGravity(), Vec3(0, 0, 0))
	local body = ball(t.World, Vec3(0, 0, 0), { RigidBody = { Mass = 2, LinearDamping = 0, AngularDamping = 0 } })
	t:Tick()
	Physics.AddImpulse(body, Vec3(4, 0, 0))
	t:Tick()
	t:ExpectNear(Physics.GetVelocity(body), Vec3(2, 0, 0), 0.001)
	Physics.AddForce(body, Vec3(0, 120, 0))
	t:Tick()
	t:ExpectNear(Physics.GetVelocity(body), Vec3(2, 1, 0), 0.001)
	Physics.AddAngularImpulse(body, Vec3(0, 1, 0))
	Physics.AddTorque(body, Vec3(0, 6, 0))
	t:Tick()
	local _, angular = Physics.GetVelocity(body)
	t:ExpectTrue(angular.y > 1)
	Physics.AddImpulse(body, Vec3(0, 0, 1), body:Get("Transform").Translation + Vec3(0.5, 0, 0))
	t:Tick()
	_, angular = Physics.GetVelocity(body)
	t:ExpectTrue(angular.y > 0)
end })

Test("Physics: queries filter by layer, sensor and entity", { Tags = { "physics" }, Run = function(t)
	local ground = floor(t.World)
	local ghost = ball(t.World, Vec3(0, 3, 0), { RigidBody = { Type = "Static", Layer = "Ghost" } })
	local zone = ball(t.World, Vec3(0, 5, 0), { RigidBody = { Type = "Static", IsSensor = true } })
	t:Tick()
	local from = Vec3(0, 10, 0)
	t:ExpectEq(Physics.Raycast(from, Down).Entity, ghost)
	t:ExpectEq(Physics.Raycast(from, Down, 100, { IncludeSensors = true }).Entity, zone)
	t:ExpectEq(Physics.Raycast(from, Down, 100, { Layers = { "Default" } }).Entity, ground)
	t:ExpectEq(Physics.Raycast(from, Down, 100, { Ignore = ghost }).Entity, ground)
	local swept = Physics.ShapeCast({ Type = "Box", HalfExtents = Vec3(1, 1, 1) }, from, Down, 100)
	t:ExpectEq(swept.Entity, ghost)
	t:ExpectNear(swept.Distance, 10 - 3.5 - 1, 0.01)
	local near = Physics.Overlap({ Type = "Capsule", Radius = 0.5, HalfHeight = 1 }, Vec3(0, 1.4, 0))
	t:ExpectEq(#near, 2)
	t:ExpectEq(#Physics.Overlap({ Type = "Sphere", Radius = 1 }, Vec3(10, 10, 10)), 0)
end })

Test("Physics: a joint breaks with an event", { Tags = { "physics" }, Run = function(t)
	local bob = ball(t.World, Vec3(0, 5, 0), { RigidBody = { Mass = 4 }, FixedJoint = { BreakForce = 20 } })
	local broken = waitForEvent(t, "JointBroken", nil, 30)
	t:ExpectEq(broken.Entity, bob)
	t:ExpectTrue(bob:Get("FixedJoint").IsBroken)
	t:Tick(30)
	t:ExpectTrue(bob:Get("Transform").Translation.y < 4.5)
end })

Test("Physics: a door opens in its frame, unless the two collide", { Tags = { "physics" }, Run = function(t)
	local function push(position, collide)
		local post = t.World:Spawn("Post", {
			Transform = { Translation = position },
			BoxCollider = { HalfExtents = Vec3(0.1, 1, 0.1) },
		})
		local door = t.World:Spawn("Door", {
			Transform = { Translation = position + Vec3(0.6, 0, 0) },
			BoxCollider = { HalfExtents = Vec3(0.5, 0.9, 0.05) },
			RigidBody = { GravityFactor = 0 },
			HingeJoint = { ConnectedEntity = post, Anchor = Vec3(-0.5, 0, 0), CollideConnected = collide },
		})
		for _ = 1, 60 do
			Physics.AddForce(door, Vec3(0, 0, 400))
			t:Tick()
		end
		return door:Get("Transform").Translation.z - position.z
	end
	t:ExpectTrue(push(Vec3(0, 1, 0), false) > 0.4)
	t:ExpectTrue(push(Vec3(10, 1, 0), true) < 0.1)
end })

Test("Physics: a large body takes a large impulse", { Tags = { "physics" }, Run = function(t)
	Physics.SetGravity(Vec3(0, 0, 0))
	local block = t.World:Spawn("Block", {
		Transform = {},
		BoxCollider = { HalfExtents = Vec3(2.5, 2.5, 2.5) }, -- 125 tonnes
		RigidBody = { LinearDamping = 0 },
	})
	t:Tick()
	Physics.AddImpulse(block, Vec3(1.25e6, 0, 0))
	t:Tick()
	t:ExpectNear(Physics.GetVelocity(block), Vec3(10, 0, 0), 0.001)
end })

Test("Physics: bad arguments are refused with a reason", { Tags = { "physics" }, Run = function(t)
	local still = floor(t.World)
	local plain = t.World:Spawn("Plain", { Transform = {} })
	local nan = 0 / 0
	t:ExpectError(function() Physics.AddForce(still, Vec3(nan, 0, 0)) end, "Physics.AddForce: value")
	t:ExpectError(function() Physics.AddForce(plain, Vec3(0, 1, 0)) end, "'Plain' has no RigidBody")
	---@diagnostic disable-next-line: param-type-mismatch
	t:ExpectError(function() Physics.AddImpulse(still, Vec3(0, 1, 0), 5) end, "argument 3 %('point'%) must be a Vec3, got a number")
	t:ExpectError(function() Physics.Raycast(Vec3(0, 0, 0), Vec3(0, 0, 0)) end, "no direction")
	t:ExpectError(function() Physics.Raycast(Vec3(0, 0, 0), Down, -1) end, "maxDistance")
	t:ExpectError(function() Physics.Raycast(Vec3(0, 0, 0), Down, 1, { Layer = {} }) end,
		"unknown key 'Layer' %(known keys: Layers, IncludeSensors, Ignore%)")
	t:ExpectError(function() Physics.Raycast(Vec3(0, 0, 0), Down, 1, { Layers = { "Nope" } }) end,
		"unknown layer 'Nope'")
	---@diagnostic disable-next-line: assign-type-mismatch
	t:ExpectError(function() Physics.Overlap({ Type = "Cone" }, Vec3(0, 0, 0)) end, "shape.Type")
	t:ExpectError(function() Physics.Overlap({ Type = "Sphere", Radius = -1 }, Vec3(0, 0, 0)) end, "shape.Radius")
	t:ExpectError(function() Physics.Overlap({ Type = "Sphere", Radius = 1, Size = 2 }, Vec3(0, 0, 0)) end,
		"unknown key 'Size'")
	t:ExpectError(function() Physics.MoveCharacter(plain, Vec3(1, 0, 0)) end, "no CharacterController")
	t:ExpectError(function() Physics.SetVelocity(plain, Vec3(1, 0, 0)) end, "no RigidBody or CharacterController")
	t:ExpectError(function() Physics.GetVelocity(plain) end, "no RigidBody or CharacterController")
	t:ExpectError(function() Physics.SetGravity(Vec3(0, nan, 0)) end, "Physics.SetGravity")
	t:ExpectError(function() Physics.DrawColliders(-1) end, "duration")
	Physics.DrawColliders()
end })

Test("Physics: the bodies of a loaded scene are there before its first tick", { Tags = { "physics" }, Run = function(t)
	local old = ball(t.World, Vec3(0, 30, 0))
	t:Tick()
	t:ExpectEq(Physics.Raycast(Vec3(0, 40, 0), Down).Entity, old)
	t.World:LoadScene("Scenes/Physics.gscene")
	t:Tick()
	-- Loaded at the end of that tick's gameplay: no physics step has run for it.
	t:ExpectEq(Physics.Raycast(Vec3(-8, 10, 0), Down).Entity, t.World:Find("Ground"))
	t:ExpectEq(Physics.Raycast(Vec3(0, 40, 0), Down).Entity, t.World:Find("Crate3"), "the old ball is gone")
end })
