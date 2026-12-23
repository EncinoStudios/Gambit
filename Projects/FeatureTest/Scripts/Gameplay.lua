-- Small systems that the feature tests drive.

local Vectors = require("Util.Vectors")

System("Spin", {
	OnUpdate = function(world, dt)
		for _, transform, spin in world:Query("Transform", "Spin") do
			transform.Rotation = Quat.AngleAxis(spin.Speed * dt, Vec3(0, 1, 0)) * transform.Rotation
			spin.Turns = spin.Turns + 1
		end
	end,
})

System("Player", {
	Phase = "Update",
	OnUpdate = function(world, dt)
		for _, transform, player in world:Query("Transform", "Player") do
			local move = Input.GetAxis2D("Move")
			transform.Translation = transform.Translation + Vectors.Flat(move) * (player.Speed * dt)
			if Input.WasPressed("Jump") then
				player.Jumps = player.Jumps + 1
				world:Emit("Jumped", { Count = player.Jumps })
			end
			if Input.WasPressed("Interact") then
				player.Interactions = player.Interactions + 1
			end
		end
	end,
})

System("Inbox", {
	OnUpdate = function(world, dt)
		for _, inbox in world:Query("Inbox") do
			for _, event in ipairs(world:Events("Jumped")) do
				inbox.Count = inbox.Count + 1
				inbox.Sum = inbox.Sum + event.Count
			end
		end
	end,
})

local Door = StateMachine.New({
	Field = "State",
	Initial = "Closed",
	States = {
		Closed = {
			Update = function(_, door)
				if door.Triggered then
					return "Open"
				end
			end,
		},
		Open = {
			Enter = function(_, door)
				door.Opened = door.Opened + 1
			end,
		},
	},
})

System("Door", {
	OnUpdate = function(world, dt)
		for entity, door in world:Query("Door") do
			Door:Update(entity, door, dt)
		end
	end,
})
