-- The animation API and behaviour as a game sees it (docs/guides/Animation.md). Scenes/Animation.gscene holds one
-- instance of Assets/Models/Rig.glb (tools/gen_test_gltf.py): "Rig" with the animator "Armature" below it. Its clips:
-- "walk" (1 s, the hips move 1.2 m towards +Z, footstep events at 0.25 and 0.75), "idle" (2 s, turns the "Spinner"
-- entity once), "wave" (1 s, the right arm, event WavePeak at 0.5), "turn" and "bow" (additive). A tick is 1/60 s.

local Scene = "Scenes/Animation.gscene"

-- Ticks until the events of `name` hold one that `condition` accepts, and returns it.
local function waitForEvent(t, name, condition, maxTicks)
	local found
	t:WaitUntil(function()
		for _, event in ipairs(t.World:Events(name)) do
			if condition(event) then
				found = event
			end
		end
		return found ~= nil
	end, maxTicks)
	return found
end

Test("Animation: a clip poses the joints and fires its markers once per loop", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		Animation.Play(hero, "walk")
		t:Tick(30)
		t:ExpectNear(Animation.GetTime(hero), 0.5, 0.0001)
		local hips = Animation.GetJointLocal(hero, "Hips")
		t:ExpectNear(hips.z, 0.6, 0.001)

		local steps = 0
		for _ = 1, 120 do
			t:Tick(1)
			for _, event in ipairs(t.World:Events("AnimationEvent")) do
				t:ExpectEq(event.Entity, hero)
				steps = steps + 1
			end
		end
		t:ExpectEq(steps, 4)
	end })

Test("Animation: speed, time and stopping act on a layer", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		t:ExpectEq(Animation.Play(hero, "walk", { Speed = 2 }), 1)
		t:Tick(15)
		t:ExpectNear(Animation.GetTime(hero), 0.5, 0.0001)
		Animation.SetSpeed(hero, 0)
		t:Tick(5)
		t:ExpectNear(Animation.GetTime(hero, "Base"), 0.5, 0.0001)
		Animation.SetTime(hero, 0.25, 1)
		t:Tick(1)
		t:ExpectNear(Animation.GetJointLocal(hero, "Hips").z, 0.3, 0.001)
		Animation.Stop(hero)
		t:Tick(1)
		t:ExpectNear(Animation.GetJointLocal(hero, "Hips").z, 0, 0.001)
	end })

Test("Animation: a crossfade and a second layer blend with what plays", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		Animation.Play(hero, "walk", { Speed = 0 })
		Animation.SetTime(hero, 0.5)
		t:Tick(1)
		local walking = Animation.GetJointLocal(hero, "Hips").z
		t:ExpectNear(walking, 0.6, 0.001)

		-- Halfway into a fade to a clip that holds the hips at z = 0, they are halfway there.
		Animation.CrossFade(hero, "turn", 1.0, { Speed = 0 })
		t:Tick(30)
		t:ExpectNear(Animation.GetJointLocal(hero, "Hips").z, walking / 2, 0.01)

		local _, armRest = Animation.GetJointLocal(hero, "LowerArm.R")
		t:ExpectEq(Animation.Play(hero, "wave", { Layer = "Arm" }), 2)
		Animation.SetLayerWeight(hero, "Arm", 0)
		t:Tick(1)
		local _, unmoved = Animation.GetJointLocal(hero, "LowerArm.R")
		t:ExpectNear(unmoved, armRest, 0.001)
		Animation.SetLayerWeight(hero, "Arm", 1)
		waitForEvent(t, "AnimationEvent", function(event)
			return event.Name == "WavePeak"
		end, 90)
		local _, waving = Animation.GetJointLocal(hero, "LowerArm.R")
		t:ExpectNear(waving, Quat.Euler(0, 0, Math.Radians(-60)), 0.1)
	end })

Test("Animation: clips move entities and root motion moves the animator", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		Animation.Play(hero, "idle")
		t:Tick(30)
		local spinner = t.World:Find("Spinner")
		t:ExpectNear(spinner:Get("Transform").Rotation, Quat.Euler(0, Math.Radians(90), 0), 0.01)

		hero:Get("Animator").RootMotion = "ApplyToTransform"
		Animation.Play(hero, "walk")
		t:Tick(90)
		t:ExpectNear(hero:Get("Transform").Translation.z, 1.8, 0.002)
		t:ExpectNear(Animation.GetJointLocal(hero, "Hips").z, 0, 0.001)
	end })

Test("Animation: joints are read in three spaces and overridden for one tick", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		t.World:Find("Rig"):Get("Transform").Translation = Vec3(5, 0, 0)
		t:Tick(1)
		local head = Animation.FindJoint(hero, "Head")
		t:ExpectEq(Animation.FindJoint(hero, "Tail"), nil)
		local model = Animation.GetJointModel(hero, head)
		t:ExpectNear(Animation.GetJointWorld(hero, "Head"), model + Vec3(5, 0, 0), 0.001)

		Animation.SetJointLocal(hero, "Head", { Rotation = Quat.Euler(0, Math.Radians(40), 0) })
		t:Tick(1)
		local _, turned = Animation.GetJointLocal(hero, head)
		t:ExpectNear(turned, Quat.Euler(0, Math.Radians(40), 0), 0.001)
		t:Tick(1)
		local _, released = Animation.GetJointLocal(hero, head)
		t:ExpectNear(released, Quat(), 0.001)

		Animation.SetJointModel(hero, "Hand.R", { Translation = Vec3(0, 1, 0.5) })
		t:Tick(1)
		t:ExpectNear(Animation.GetJointModel(hero, "Hand.R"), Vec3(0, 1, 0.5), 0.001)
		-- The torch hangs at the hand (BoneAttachment).
		local torch = t.World:Find("Torch")
		t:ExpectNear(torch:WorldPosition(), Animation.GetJointWorld(hero, "Hand.R"), 0.15)
	end })

Test("Animation: a model is instantiated at runtime and animates by itself", { Scene = Scene, Tags = { "animation" },
	Run = function(t)
		local clone = t.World:Instantiate("Assets/Models/Rig.glb", { Position = Vec3(3, 0, 0), Name = "Clone" })
		local armature = clone:Children()[1]
		Animation.Play(armature, "walk")
		t:Tick(30)
		t:ExpectNear(Animation.GetJointWorld(armature, "Hips"), Vec3(3, 1, 0.6), 0.05)
		t:ExpectNear(Animation.GetJointLocal(t.World:Find("Armature"), "Hips").z, 0, 0.001)
	end })

Test("Animation: tweens move fields and say when they arrive", { Tags = { "animation" },
	Run = function(t)
		local box = t.World:Spawn("Box", { Transform = {} })
		Animation.Tween(box, "Transform.Translation", Vec3(4, 0, 0), 1.0)
		Animation.Tween(box, "Transform.Scale.y", 3, 1.0, "QuadIn")
		t:Tick(30)
		t:ExpectNear(box:Get("Transform").Translation.x, 2, 0.001)
		t:ExpectNear(box:Get("Transform").Scale.y, 1.5, 0.001)
		local arrived = waitForEvent(t, "TweenFinished", function(event)
			return event.Field == "Transform.Translation"
		end, 40)
		t:ExpectEq(arrived.Entity, box)
		t:ExpectEq(box:Get("Transform").Translation, Vec3(4, 0, 0))

		Animation.Tween(box, "Transform.Translation.x", 0, 1.0, { From = 8, Mode = "PingPong", Delay = 0.5 })
		t:Tick(60)
		t:ExpectNear(box:Get("Transform").Translation.x, 4, 0.001)
		t:ExpectEq(Animation.StopTween(box), 1)
		t:Tick(30)
		t:ExpectNear(box:Get("Transform").Translation.x, 4, 0.001)
	end })

Test("Animation: names and values that do not exist are errors where they are used", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		t:ExpectError(function() Animation.Play(hero, "run") end, "no clip 'run'")
		t:ExpectError(function() Animation.Play(t.World:Find("Rig"), "walk") end, "no Animator")
		t:ExpectError(function() Animation.Play(hero, "walk", { Fde = 1 }) end, "unknown key 'Fde'")
		t:ExpectError(function() Animation.GetJointLocal(hero, "Tail") end, "no joint 'Tail'")
		t:ExpectError(function() Animation.SetLayerWeight(hero, "Legs", 1) end, "no such layer")
		t:ExpectError(function() Animation.SetLayerWeight(hero, 1, 2) end, "weight must be a number")
		t:ExpectError(function() Animation.Tween(hero, "Transform.Position", Vec3(), 1) end, "no field 'Position'")
		t:ExpectError(function() Animation.Tween(hero, "Transform.Translation", 1, 1) end, "3 numbers")
		t:ExpectError(function() Animation.Tween(hero, "Transform.Translation", Vec3(), 1, "Quad") end,
			"unknown easing")
		-- The options are one argument: a sixth would be dropped, a loop without a duration cannot be.
		t:ExpectError(function()
			Animation.Tween(hero, "Transform.Translation.x", 1, 0, "Linear", { Mode = "Loop" })
		end, "takes at most 5 arguments, got 6")
		t:ExpectError(function() Animation.Tween(hero, "Transform.Translation.x", 1, 0, { Mode = "Loop" }) end,
			"needs a duration")
	end })

Test("Animation: a layer is stopped by its number, also when another has its name", { Scene = Scene,
	Tags = { "animation" },
	Run = function(t)
		local hero = t.World:Find("Armature")
		Animation.Play(hero, "walk")
		Animation.Play(hero, "wave", { Layer = "Arms" })
		local layers = hero:Get("Animator").Layers
		layers[2].Name = layers[1].Name
		Animation.Stop(hero, 2)
		t:Tick(1)
		t:Expect(layers[1].Clip ~= layers[2].Clip, "only one layer has stopped")
		t:ExpectNear(Animation.GetTime(hero, 1), 1 / 60, 0.001)
		t:ExpectEq(Animation.GetTime(hero, 2), 0)
	end })

-- What a third-person character does: the clip walks, the controller decides how far that gets, the arms do their own.
Test("Animation: root motion walks a character, which a wall stops, while a layer waves", { Tags = { "animation" },
	Run = function(t)
		t.World:Spawn("Ground", { Transform = { Translation = Vec3(0, -0.5, 0) }, RigidBody = { Type = "Static" },
			BoxCollider = { HalfExtents = Vec3(10, 0.5, 10) } })
		t.World:Spawn("Wall", { Transform = { Translation = Vec3(0, 1, 2.5) }, RigidBody = { Type = "Static" },
			BoxCollider = { HalfExtents = Vec3(2, 1, 0.5) } })
		local hero = t.World:Spawn("Hero", { Transform = { Translation = Vec3(0, 0.9, 0) }, CharacterController = {} })
		local model = t.World:Instantiate("Assets/Models/Rig.glb", { Parent = hero, Position = Vec3(0, -0.9, 0) })
		local armature = model:Children()[1]
		armature:Get("Animator").RootMotion = "Extract"
		Animation.Play(armature, "walk")
		Animation.Play(armature, "wave", { Layer = "Arms", Loop = true })
		armature:Get("Animator").Layers[2].Mask.Include = { "UpperArm.R" }

		t:Tick(1) -- the animator has a pose from its first tick on
		local function walk(ticks)
			for _ = 1, ticks do
				local step = armature:Get("Pose").RootMotionTranslation
				Physics.MoveCharacter(hero, Vec3(step.x, 0, step.z) * 60)
				t:Tick(1)
			end
		end
		walk(60)
		-- The clip walks 1.2 m a second.
		t:ExpectNear(hero:Get("Transform").Translation.z, 1.2, 0.1)
		t:ExpectNear(Animation.GetJointLocal(armature, "Hips").z, 0, 0.001)
		local _, arm = Animation.GetJointLocal(armature, "UpperArm.R")
		t:Expect(arm ~= Quat(), "the arm waves while the legs walk")
		walk(120)
		-- 3.6 m of steps end at the wall, whose face is at 2 m.
		t:Expect(hero:Get("Transform").Translation.z < 1.9, "the wall stops the character")
	end })
