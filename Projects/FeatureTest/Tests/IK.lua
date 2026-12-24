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
