-- How the functions of the engine's library check their arguments: they say the same as the functions the engine binds
-- from C++ (D-133). `...` is checked by each function itself (D-129).

local type, tostring = type, tostring
local Support = require("Gambit.Support") -- made by the engine for this library only (ScriptEngine.cpp)

local Arguments = {}

-- Raises an error at the line of the script that called the library, whichever function of the library finds it.
Arguments.Fail = Support.Fail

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

-- Fails the call of the function `name` unless `condition` holds. `expected` is what the documentation says: "a table".
function Arguments.Check(condition, value, name, position, parameter, expected)
	if condition then
		return
	end
	local problem = " must be " .. expected .. ", got " .. Arguments.Describe(value)
	if value == nil then
		problem = " is missing, it must be " .. expected
	end
	Arguments.Fail(name .. ": argument " .. position .. " ('" .. parameter .. "')" .. problem)
end

return Arguments
