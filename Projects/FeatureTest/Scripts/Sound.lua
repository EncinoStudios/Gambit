-- The sound of Scenes/Audio.gscene (docs/guides/Audio.md): music that crosses over, footsteps that follow the events of
-- the walking rig and a humming source that passes the listener.

System("Music", {
	OnUpdate = function(world)
		for entity, plan in world:Query("MusicPlan") do
			if not plan.Started then
				Audio.PlayMusic(plan.First, { Volume = plan.Volume })
				plan.Started = true
			elseif not plan.Switched and world.Time >= plan.At then
				Audio.PlayMusic(plan.Next, { Volume = plan.Volume, Fade = plan.Fade })
				plan.Switched = true
			end
		end
	end,
})

System("Footsteps", {
	Phase = "LateUpdate",
	OnUpdate = function(world)
		for _, event in ipairs(world:Events("AnimationEvent")) do
			local walker = event.Entity
			if walker:IsValid() and walker:Has("Footsteps") and event.Name:find("^Footstep") then
				local footsteps = walker:Get("Footsteps")
				Audio.PlayOneShot(footsteps.Sound, {
					Position = walker:WorldPosition(),
					Volume = footsteps.Volume,
					MinDistance = 4,
					Pitch = event.Name == "FootstepL" and 1 or 1.25,
				})
				footsteps.Steps = footsteps.Steps + 1
			end
		end
	end,
})

System("PassBy", {
	OnUpdate = function(world, dt)
		for entity, passBy in world:Query("PassBy") do
			local transform = entity:Get("Transform")
			transform.Translation = transform.Translation + passBy.Velocity * dt
		end
	end,
})
