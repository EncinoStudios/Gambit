-- Foot placement with two-bone IK (docs/guides/Animation.md): the hips come down to the lower ground, each foot stands
-- on what is under it, at its height and along its slope. For a character that stands upright; one that walks would
-- also have to keep the lift that its clips give the feet, for example by tweening the Weight of the limbs.

Component("FootPlacement", {
	Reach = 0.5, -- how far above and below the character's feet ground is looked for
	AnkleHeight = 0.09, -- of the foot joint above the sole, as the rig has it
	HipsHeight = 1.0, -- of the joint Hips in the rest pose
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

System("FootPlacement", {
	Phase = "Update", -- before the Animation phase, which solves the IK
	OnUpdate = function(world)
		for entity, settings in world:Query("FootPlacement") do
			local position, rotation = entity:WorldPosition(), entity:WorldRotation()
			-- Where each ankle belongs, and how far the hips have to come down for the lower one.
			local grounds, lowest = {}, 0
			for _, side in ipairs({ "L", "R" }) do
				local hip = Animation.GetJointWorld(entity, "UpperLeg." .. side)
				local from = Vec3(hip.x, position.y + settings.Reach, hip.z)
				local hit = Physics.Raycast(from, -Up, 2 * settings.Reach, { Ignore = entity })
				grounds[side] = false
				if hit then
					local ankle = hit.Point + hit.Normal * settings.AnkleHeight
					grounds[side] = { Ankle = ankle, Normal = hit.Normal, Point = hit.Point }
					lowest = math.min(lowest, ankle.y - position.y - settings.AnkleHeight)
				end
			end
			Animation.SetJointLocal(entity, "Hips", { Translation = Vec3(0, settings.HipsHeight + lowest, 0) })

			for _, side in ipairs({ "L", "R" }) do
				local hit, foot = grounds[side], "Foot." .. side
				if hit then
					Animation.SetTwoBoneIK(entity, foot, {
						Target = hit.Ankle,
						Rotation = turning(Up, hit.Normal) * rotation,
						RotationWeight = 1,
						-- Knees bend forwards.
						Pole = hit.Point + Up * 0.5 + rotation * Vec3(0, 0, 1),
					})
				else
					Animation.RemoveIK(entity, foot)
				end
			end
		end
	end,
})
