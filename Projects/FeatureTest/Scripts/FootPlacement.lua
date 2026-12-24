-- Foot placement (docs/guides/Animation.md): the feet follow the ground under them and the hips come down to the lower
-- one. All of it is added to what the clips do, so a foot that a walk lifts is lifted above a slope or a step just as
-- well, and on flat ground nothing changes. For an upright character of scale 1 whose animator stands on its feet.

Component("FootPlacement", {
	Reach = 0.5, -- how far above and below the character's feet ground is looked for
	AnkleHeight = 0.09, -- of the foot joint above the sole, as the rig has it
	FootSpeed = 3.0, -- how fast a foot goes to ground of another height, in metres per second: faster than slopes rise
	HipsSpeed = 1.0, -- the same for the hips
	TiltSpeed = 6.0, -- how fast a foot tilts, in radians per second
	-- Where the character stands, as the system goes on from tick to tick: heights in the world, so that nothing moves
	-- when the character itself is lifted onto a step.
	Standing = false,
	HipsGround = 0.0,
	GroundL = 0.0,
	GroundR = 0.0,
	NormalL = Vec3(0, 1, 0),
	NormalR = Vec3(0, 1, 0),
})

local Up = Vec3(0, 1, 0)

-- The shortest rotation that turns the direction `from` into `to` (both of length 1, not opposite).
local function turning(from, to)
	local axis = from:Cross(to)
	local sine = axis:Length()
	if sine < 1e-6 then
		return Quat()
	end
	return Quat.AngleAxis(math.atan(sine, from:Dot(to)), axis:Normalize())
end

-- `height` brought nearer to `target` by up to `step`; what is further away than `reach` was not walked to.
local function follow(height, target, step, reach)
	if math.abs(target - height) > reach then
		return target
	end
	return Math.MoveTowards(height, target, step)
end

local function tilt(normal, target, step)
	local way = target - normal
	local length = way:Length()
	if length <= step then
		return target
	end
	return (normal + way * (step / length)):Normalize()
end

System("FootPlacement", {
	Phase = "PostPhysics", -- after physics has moved the character, before the Animation phase that solves the IK
	OnUpdate = function(world, dt)
		for entity, feet in world:Query("FootPlacement") do
			local position, rotation = entity:WorldPosition(), entity:WorldRotation()
			local lowest = math.huge
			for _, side in ipairs({ "L", "R" }) do
				local joint, ground, normal = "Foot." .. side, "Ground" .. side, "Normal" .. side
				-- The ground below the place where the clip had the foot, before its sole was put on the slope.
				local foot = Animation.GetJointWorld(entity, joint) - (feet[normal] - Up) * feet.AnkleHeight
				local from = Vec3(foot.x, position.y + feet.Reach, foot.z)
				local hit = Physics.Raycast(from, -Up, 2 * feet.Reach, { Ignore = entity })
				-- Without any, and where it is flat but for rounding, the foot goes as the clip has it.
				local height, slope = position.y, Up
				if hit and math.abs(hit.Point.y - position.y) > 0.001 then
					height = hit.Point.y
				end
				if hit and hit.Normal.y < 0.9999 then
					slope = hit.Normal
				end
				if feet.Standing then
					height = follow(feet[ground], height, feet.FootSpeed * dt, feet.Reach)
					slope = tilt(feet[normal], slope, feet.TiltSpeed * dt)
				end
				feet[ground], feet[normal] = height, slope

				local offset = Up * (height - position.y) + (slope - Up) * feet.AnkleHeight
				lowest = math.min(lowest, offset.y)
				Animation.SetTwoBoneIK(entity, joint, {
					FromPose = true,
					Offset = offset,
					Rotation = turning(Up, slope),
					RotationWeight = 1,
					-- A knee that has to bend does so forwards, also from a leg that is straight.
					Pole = offset ~= Vec3() and foot + Up * 0.5 + rotation * Vec3(0, 0, 1),
				})
			end
			-- The hips, by their ground too: they do not jump when the character does.
			local hips = position.y + lowest
			if feet.Standing then
				hips = follow(feet.HipsGround, hips, feet.HipsSpeed * dt, feet.Reach)
			end
			feet.HipsGround, feet.Standing = hips, true
			if hips ~= position.y then
				Animation.OffsetJoint(entity, "Hips", { Translation = Up * (hips - position.y) })
			end
		end
	end,
})
