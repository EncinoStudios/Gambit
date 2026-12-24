-- The components the feature tests use.

Component("Spin", { Speed = 1.0, Turns = Int(0) })
Component("Player", { Speed = 5.0, Jumps = Int(0), Interactions = Int(0) })
Component("Inbox", { Count = Int(0), Sum = Int(0) })
Component("Door", { State = "Closed", Triggered = false, Opened = Int(0) })
Component("Loot", {
	Item = "",
	Mode = Enum({ "Idle", "Falling" }, "Idle"),
	Target = EntityRef(),
	Scores = Array(Int(), { 1, 2 }),
	Tint = Color4(1, 1, 1, 1),
})
-- Sound (Scenes/Audio.gscene).
Component("Footsteps", { Sound = "Assets/Audio/Step.wav", Volume = 0.8, Steps = Int(0) })
Component("PassBy", { Velocity = Vec3(5, 0, 0) })
Component("MusicPlan", { First = "Assets/Audio/Day.ogg", Next = "Assets/Audio/Night.ogg", At = 4.0, Fade = 2.0,
	Volume = 0.4, Started = false, Switched = false })
