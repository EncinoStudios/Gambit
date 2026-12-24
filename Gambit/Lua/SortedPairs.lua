-- SortedPairs(t [, compare]): iterates the entries of `t` in a deterministic order (D-011). `pairs` visits keys in an
-- order that depends on how the table was built, and on memory addresses for table, function and userdata keys, so
-- gameplay code whose result depends on the order uses SortedPairs. Without `compare`, keys are ordered by type
-- (booleans, then numbers, then strings) and then by value; other kinds of keys need a `compare` function. Entries added
-- or removed while iterating are not seen; the values are read when the iteration reaches their key.
--
-- Lua drops arguments that a function does not name. The functions of the engine refuse them (D-129), those of this
-- library by the look at `...` at their beginning.

local next, type, sort = next, type, table.sort
local Arguments = require("Gambit.Arguments")
local Fail = Arguments.Fail

local KeyRanks = { boolean = 1, number = 2, string = 3 }

local function DefaultLess(a, b)
	local rankA, rankB = KeyRanks[type(a)], KeyRanks[type(b)]
	if rankA ~= rankB then
		return rankA < rankB
	end
	if rankA == 1 then
		return not a and b
	end
	return a < b
end

local function SortedPairs(t, compare, ...)
	if ... ~= nil then
		Fail("SortedPairs: takes at most 2 arguments")
	end
	Arguments.Check(type(t) == "table", t, "SortedPairs", 1, "t", "a table")
	Arguments.Check(compare == nil or type(compare) == "function", compare, "SortedPairs", 2, "compare", "a function")
	local keys = {}
	for key in next, t do
		if compare == nil and KeyRanks[type(key)] == nil then
			Fail("SortedPairs: a key of type " .. type(key) .. " has no natural order: pass a compare function")
		end
		keys[#keys + 1] = key
	end
	sort(keys, compare or DefaultLess)
	local index = 0
	return function()
		index = index + 1
		local key = keys[index]
		if key ~= nil then
			return key, t[key]
		end
	end
end

return SortedPairs
