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
