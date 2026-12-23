-- A module that the gameplay scripts share (require).

local Vectors = {}

function Vectors.Flat(v)
	return Vec3(v.x, 0, v.y)
end

return Vectors
