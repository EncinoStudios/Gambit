-- Inverse kinematics as a game uses it (docs/guides/Animation.md), on the rig of Scenes/Animation.gscene: the animator
-- "Armature" stands at the origin and faces +Z. Scripts/FootPlacement.lua is the foot placement example.

local Scene = "Scenes/Animation.gscene"

local function ground(world, name, center, halfExtents, rotation)
	return world:Spawn(name, {
		Transform = { Translation = center, Rotation = rotation or Quat() },
		BoxCollider = { HalfExtents = halfExtents },
		RigidBody = { Type = "Static" },
	})
end

local function jointPosition(hero, joint)
	local position = Animation.GetJointWorld(hero, joint)
	return position
end

Test("IK: a hand follows an entity, and a head looks at it", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		local ball = t.World:Spawn("Ball", { Transform = { Translation = Vec3(0.4, 1.3, 0.3) } })
		t:ExpectEq(Animation.SetTwoBoneIK(hero, "Hand.L", { Target = ball }), 1)
		t:ExpectEq(Animation.SetLookAt(hero, "Head", { Target = ball, Shares = { Neck = 0.5 }, MaxAngle = 180 }), 1)
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hand.L"), Vec3(0.4, 1.3, 0.3), 0.0001)
		ball:Get("Transform").Translation = Vec3(0.3, 1.5, 0.4)
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hand.L"), Vec3(0.3, 1.5, 0.4), 0.0001)
		local head, rotation = Animation.GetJointWorld(hero, "Head")
		t:ExpectNear(rotation * Vec3(0, 0, 1), (Vec3(0.3, 1.5, 0.4) - head):Normalize(), 0.001)

		-- The elements of the components are data: scripts, tweens and the inspector change them.
		hero:Get("TwoBoneIK").Limbs[1].Weight = 0
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hand.L"), Vec3(0.74, 1.45, 0), 0.0001)
		Animation.Tween(hero, "TwoBoneIK.Limbs.1.Weight", 1, 0.5)
		t:Tick(30)
		t:ExpectNear(jointPosition(hero, "Hand.L"), Vec3(0.3, 1.5, 0.4), 0.0001)

		t:ExpectEq(Animation.RemoveIK(hero, "Hand.L"), 1)
		t:ExpectEq(hero:Get("TwoBoneIK"), nil)
		t:ExpectEq(Animation.RemoveIK(hero), 1)
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hand.L"), Vec3(0.74, 1.45, 0), 0.0001)
	end })

Test("IK: the same element is changed by calling again, and a chain keeps its limits", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		local target = Vec3(0.45, 1.7, 0.25)
		t:ExpectEq(Animation.SetChainIK(hero, "Hand.L", { Root = "Shoulder.L", Target = target, Iterations = 60 }), 1)
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hand.L"), target, 0.002)
		t:ExpectEq(Animation.SetChainIK(hero, "Hand.L", {
			Limits = { ["Shoulder.L"] = { Cone = 5 }, ["LowerArm.L"] = { Axis = Vec3(0, 1, 0), Min = -90, Max = 0 } },
		}), 1)
		t:ExpectEq(#hero:Get("ChainIK").Chains, 1)
		t:ExpectEq(#hero:Get("ChainIK").Chains[1].Limits, 2)
		t:Tick(1)
		local _, shoulder = Animation.GetJointLocal(hero, "Shoulder.L")
		t:Expect(shoulder.w > math.cos(Math.Radians(5.01) / 2), "the shoulder stays in its cone")
		local _, elbow = Animation.GetJointLocal(hero, "LowerArm.L")
		t:ExpectNear(elbow.x, 0, 0.0001)
		t:ExpectNear(elbow.z, 0, 0.0001)
		t:Expect(elbow.y <= 0.0001, "the elbow bends one way only")
	end })

Test("IK: what cannot be is an error of the call, and leaves nothing behind", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		local target = Vec3(0, 1, 1)
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hand.L") end, "needs a Target")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Tail", { Target = target }) end, "no joint 'Tail'")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hips", { Target = target }) end, "no joint above")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hand.L", { Target = target, Root = "Head" }) end,
			"no joint 'Head' above")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hand.L", { Target = target, Weight = 2 }) end, "Weight")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hand.L", { Target = Vec3(0 / 0, 0, 0) }) end, "finite")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hand.L", { Target = target, Offset = Vec3() }) end,
			"Offset")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Hand.L", { Target = target, Speed = 1 }) end,
			"unknown key 'Speed'")
		t:ExpectError(function() Animation.SetChainIK(hero, "Hand.L", { Target = target }) end, "needs a Root")
		t:ExpectError(function() Animation.SetChainIK(hero, "Hand.L", { Root = "Head", Target = target }) end,
			"no joint above")
		t:ExpectError(function()
			Animation.SetChainIK(hero, "Hand.L",
				{ Root = "Shoulder.L", Target = target, Limits = { Head = { Cone = 1 } } })
		end, "does not turn")
		t:ExpectError(function() Animation.SetLookAt(hero, "Head", { Target = target, Shares = { Hips = -1 } }) end,
			"Shares")
		t:ExpectError(function() Animation.SetLookAt(hero, "Head", { Target = target, Shares = { ["Hand.L"] = 1 } }) end,
			"no joint above")
		t:ExpectError(function() Animation.SetLookAt(hero, "Head", { Target = target, Forward = Vec3() }) end,
			"directions")
		t:ExpectEq(hero:Get("TwoBoneIK"), nil)
		t:ExpectEq(hero:Get("ChainIK"), nil)
		t:ExpectEq(hero:Get("LookAt"), nil)
	end })

Test("IK: joints move on top of the pose, and a limb holds on to where the pose has it", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		-- In the rest pose the legs are straight: the hips can only come down.
		local hips, foot = jointPosition(hero, "Hips"), jointPosition(hero, "Foot.L")
		local down, turn = Vec3(0, -0.1, 0), Quat.AngleAxis(Math.Radians(20), Vec3(1, 0, 0))
		t:ExpectEq(Animation.SetTwoBoneIK(hero, "Foot.L", { FromPose = true, RotationWeight = 1 }), 1)
		Animation.OffsetJoint(hero, "Hips", { Translation = down })
		Animation.OffsetJoint(hero, "Head", { Rotation = turn })
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hips"), hips + down, 0.0001)
		t:ExpectNear(jointPosition(hero, "Foot.L"), foot, 0.0001)
		local _, head = Animation.GetJointModel(hero, "Head")
		t:ExpectNear(head * Vec3(0, 0, 1), turn * Vec3(0, 0, 1), 0.0001)
		-- An offset is for one tick, the limb stays; what is not named is kept.
		Animation.SetTwoBoneIK(hero, "Foot.L", { Offset = Vec3(0, 0.2, 0.1), Rotation = turn })
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Hips"), hips, 0.0001)
		t:ExpectNear(jointPosition(hero, "Foot.L"), foot + Vec3(0, 0.2, 0.1), 0.0001)
		local _, sole = Animation.GetJointWorld(hero, "Foot.L")
		t:ExpectNear(sole * Vec3(0, 1, 0), turn * Vec3(0, 1, 0), 0.0001)

		-- A Target takes the place of FromPose, and the other way round.
		t:ExpectError(function()
			Animation.SetTwoBoneIK(hero, "Foot.L", { Target = foot, FromPose = true })
		end, "in place of a Target")
		t:ExpectError(function() Animation.SetTwoBoneIK(hero, "Foot.L", { FromPose = false }) end, "needs a Target")
		Animation.SetTwoBoneIK(hero, "Foot.L", { Target = foot + Vec3(0, 0.1, 0) })
		t:ExpectEq(hero:Get("TwoBoneIK").Limbs[1].FromPose, false)
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Foot.L"), foot + Vec3(0, 0.1, 0), 0.0001)
		Animation.SetTwoBoneIK(hero, "Foot.L", { FromPose = true })
		t:Tick(1)
		t:ExpectNear(jointPosition(hero, "Foot.L"), foot, 0.0001)

		t:ExpectError(function() Animation.OffsetJoint(hero, "Hips", { Scale = Vec3(1, 1, 1) }) end, "Scale")
		t:ExpectError(function() Animation.OffsetJoint(hero, "Hips", { Translation = Vec3(0 / 0, 0, 0) }) end, "finite")
		t:ExpectError(function() Animation.OffsetJoint(hero, "Tail", { Translation = down }) end, "no joint 'Tail'")
	end })

Test("IK: foot placement stands the feet on a step and a slope and lowers the hips", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		-- A step of 0.2 m under the left foot, ground 0.1 m down that slopes by 20 degrees under the right one.
		ground(t.World, "Step", Vec3(0.3, 0.1, 0), Vec3(0.25, 0.1, 0.4))
		local slope = Quat.AngleAxis(Math.Radians(20), Vec3(1, 0, 0))
		local normal = slope * Vec3(0, 1, 0)
		ground(t.World, "Slope", Vec3(-0.3, -0.1, 0) - normal * 0.1, Vec3(0.25, 0.1, 0.4), slope)
		hero:Add("FootPlacement")
		t:Tick(5)
		-- Down by the 0.1 m of the slope, and by what its tilt takes from the ankle's height.
		t:ExpectNear(jointPosition(hero, "Hips").y, 0.9 - 0.09 * (1 - math.cos(Math.Radians(20))), 0.001)
		t:ExpectNear(jointPosition(hero, "Foot.L"), Vec3(0.1, 0.29, 0), 0.001)
		local right, rotation = Animation.GetJointWorld(hero, "Foot.R")
		t:ExpectNear(right, Vec3(-0.1, -0.1, 0) + normal * 0.09, 0.001)
		t:ExpectNear(rotation * Vec3(0, 1, 0), normal, 0.001)
		-- The knee of the raised leg bends forwards.
		t:Expect(jointPosition(hero, "LowerLeg.L").z > 0.1, "the knee is in front")
	end })

-- Walks the hero for `ticks` over ground of the height `ground(z)`, and returns what `visit` says after every tick.
local function walk(t, hero, ticks, ground, visit)
	hero:Get("Animator").RootMotion = "Extract"
	Animation.Play(hero, "walk")
	Animation.SetTime(hero, 0)
	local seen = {}
	for tick = 1, ticks do
		local transform = hero:Get("Transform")
		transform.Translation = Vec3(0, ground(1.2 * (tick - 1) / 60), 1.2 * (tick - 1) / 60)
		t:Tick(1)
		seen[tick] = visit()
	end
	return seen
end

local Legs = { "Hips", "UpperLeg.L", "LowerLeg.L", "Foot.L", "UpperLeg.R", "LowerLeg.R", "Foot.R" }

local function legsOf(hero)
	local legs = {}
	for _, joint in ipairs(Legs) do
		local position, rotation = Animation.GetJointWorld(hero, joint)
		local place, turn = Animation.GetJointLocal(hero, joint)
		legs[joint] = { Position = position, Rotation = rotation, Local = { place, turn } }
	end
	return legs
end

local function flat()
	return 0
end

Test("IK: foot placement leaves a walk on flat ground as it is, bit for bit", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		local clip = walk(t, hero, 90, flat, function() return legsOf(hero) end)
		ground(t.World, "Floor", Vec3(0, -0.5, 0), Vec3(5, 0.5, 5))
		hero:Add("FootPlacement")
		local placed = walk(t, hero, 90, flat, function() return legsOf(hero) end)
		for tick = 1, 90 do
			for _, joint in ipairs(Legs) do
				local was, is = clip[tick][joint].Local, placed[tick][joint].Local
				if was[1] ~= is[1] or was[2] ~= is[2] then
					t:Expect(false, string.format("%s differs in tick %d", joint, tick))
				end
			end
		end
		t:ExpectEq(#hero:Get("TwoBoneIK").Limbs, 2)
	end })

Test("IK: feet that walk up a slope are lifted above it as on flat ground, and tilt with it", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		local clip = walk(t, hero, 90, flat, function() return legsOf(hero) end)
		local slope = Quat.AngleAxis(Math.Radians(-15), Vec3(1, 0, 0))
		local normal = slope * Vec3(0, 1, 0)
		local function height(z)
			return z * math.tan(Math.Radians(15))
		end
		ground(t.World, "Slope", -normal * 0.5, Vec3(5, 0.5, 5), slope)
		hero:Add("FootPlacement")
		local placed = walk(t, hero, 90, height, function() return legsOf(hero) end)
		local tilted = true
		-- In the first ticks the feet go to their ground from where the walk before ended.
		for tick = 10, 90 do
			local lower = 0
			for _, joint in ipairs({ "Foot.L", "Foot.R" }) do
				local was, is = clip[tick][joint], placed[tick][joint]
				local wanted = was.Position + Vec3(0, height(was.Position.z), 0) + (normal - Vec3(0, 1, 0)) * 0.09
				-- The script looks below where the foot was a tick ago: a swinging foot is that much behind.
				t:ExpectNear(is.Position, wanted, 0.015)
				tilted = tilted and (is.Rotation * Vec3(0, 1, 0)):Dot(slope * (was.Rotation * Vec3(0, 1, 0))) > 0.9999
				lower = math.min(lower, height(was.Position.z) - height(clip[tick].Hips.Position.z))
			end
			-- The hips come down to the lower foot.
			local down = placed[tick].Hips.Position.y - clip[tick].Hips.Position.y
				- height(1.2 * (tick - 1) / 60)
			t:Expect(down < 0.02 and down > lower - 0.05, "the hips follow the lower foot, not " .. down)
		end
		t:Expect(tilted, "the feet lie along the slope")
	end })

Test("IK: feet and hips do not jump on stairs, and stand on their steps afterwards", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		local clip = walk(t, hero, 120, flat, function() return legsOf(hero) end)
		-- Steps of 0.17 m every 0.3 m.
		local function height(z)
			return 0.17 * math.max(0, math.floor((z + 0.05) / 0.3))
		end
		ground(t.World, "Floor", Vec3(0, -0.5, 0), Vec3(5, 0.5, 5))
		for step = 1, 10 do
			ground(t.World, "Step" .. step, Vec3(0, 0.17 * step - 0.5, 0.3 * step - 0.05 + 2), Vec3(1, 0.5, 2))
		end
		hero:Add("FootPlacement")
		local placed = walk(t, hero, 120, height, function() return legsOf(hero) end)
		local function rise(run, tick, joint)
			return run[tick][joint].Position.y - run[tick - 1][joint].Position.y
		end
		for tick = 2, 120 do
			for joint, speed in pairs({ ["Foot.L"] = 3, ["Foot.R"] = 3, Hips = 1 }) do
				local more = rise(placed, tick, joint) - rise(clip, tick, joint)
				if math.abs(more) > speed / 60 + 0.002 then
					t:Expect(false, string.format("%s jumps by %.3f m in tick %d", joint, more, tick))
				end
			end
		end
		-- Standing still, every foot is on what is below it.
		Animation.Stop(hero)
		t:Tick(60)
		local lowest = math.huge
		for _, joint in ipairs({ "Foot.L", "Foot.R" }) do
			local foot = jointPosition(hero, joint)
			t:ExpectNear(foot.y, height(foot.z) + 0.09, 0.001)
			lowest = math.min(lowest, height(foot.z))
		end
		t:ExpectNear(jointPosition(hero, "Hips").y, lowest + 1, 0.001)
	end })
