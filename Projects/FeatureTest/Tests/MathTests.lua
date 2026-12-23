Test("Math: vectors add, scale and measure", { Tags = { "math" }, Run = function(t)
	local v = Vec3(1, 2, 3) + Vec3(3, 2, 1) * 2
	t:ExpectEq(v, Vec3(7, 6, 5))
	t:ExpectNear(Vec3(3, 4, 0):Length(), 5)
	t:ExpectNear(Vec3(1, 0, 0):Cross(Vec3(0, 1, 0)), Vec3(0, 0, 1))
	t:ExpectNear(Vec2.Lerp(Vec2(0, 0), Vec2(2, 4), 0.5), Vec2(1, 2))
	t:ExpectNear(Vec4(2, 0, 0, 0):Normalize(), Vec4(1, 0, 0, 0))
end })

Test("Math: quaternions and matrices transform points", { Tags = { "math" }, Run = function(t)
	local quarter = Quat.AngleAxis(Math.Pi / 2, Vec3(0, 1, 0))
	t:ExpectNear(quarter * Vec3(1, 0, 0), Vec3(0, 0, -1), 1e-4)
	local matrix = Mat4.TRS(Vec3(1, 0, 0), quarter, Vec3(2, 2, 2))
	t:ExpectNear(matrix:TransformPoint(Vec3(1, 0, 0)), Vec3(1, 0, -2), 1e-4)
	t:ExpectNear(matrix:Inverse():TransformPoint(Vec3(1, 0, -2)), Vec3(1, 0, 0), 1e-4)
end })

Test("Math: helpers clamp, interpolate and wrap angles", { Tags = { "math" }, Run = function(t)
	t:ExpectEq(Math.Clamp(5, 0, 3), 3)
	t:ExpectNear(Math.Lerp(2, 4, 0.5), 3)
	t:ExpectNear(Math.SmoothStep(0, 1, 0.5), 0.5)
	t:ExpectNear(Math.Degrees(Math.Radians(90)), 90, 1e-4)
	t:ExpectNear(Math.DeltaAngle(Math.Radians(350), Math.Radians(10)), Math.Radians(20), 1e-4)
end })

Test("Math: transcendental functions are deterministic", { Tags = { "math", "determinism" }, Run = function(t)
	t:RecordReplay()
	local e = t.World:Spawn("sine", { Transform = {} })
	for step = 1, 20 do
		e:Get("Transform").Translation = Vec3(math.sin(step), math.exp(step / 10), math.atan(step, 3))
		t:Tick()
	end
end })
