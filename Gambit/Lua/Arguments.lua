-- How the functions of the engine's library check their arguments: they say the same as the functions the engine binds
-- from C++ (D-133). `...` is checked by each function itself (D-129).

local type, error, tostring = type, error, tostring

local Arguments = {}

-- "nil", "a number", "a Vec3", "an Entity".
function Arguments.Describe(value)
	local kind = type(value)
	if kind == "nil" then
		return "nil"
	end
	if kind == "userdata" then
		kind = tostring(value):match("^%a%w*") or "object"
	end
	return (kind:find("^[AEIOUaeiou]") and "an " or "a ") .. kind
end

-- Unless `condition` holds, fails the call of the function that checks, at the line that called it. `expected` is what
-- the documentation says: "a table". `helpers` counts the functions between that one and this one.
function Arguments.Check(condition, value, name, position, parameter, expected, helpers)
	if condition then
		return
	end
	local problem = " must be " .. expected .. ", got " .. Arguments.Describe(value)
	if value == nil then
		problem = " is missing, it must be " .. expected
	end
	error(name .. ": argument " .. position .. " ('" .. parameter .. "')" .. problem, 3 + (helpers or 0))
end

return Arguments
