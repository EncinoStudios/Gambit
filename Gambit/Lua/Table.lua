-- Table: helpers for plain-data tables. Keys are visited in SortedPairs order, so the results never depend on the
-- order of `pairs` (D-011).

local SortedPairs = require("Gambit.SortedPairs")
local next, type, getmetatable, setmetatable = next, type, getmetatable, setmetatable
local Arguments = require("Gambit.Arguments")
local Fail = Arguments.Fail

local Table = {}

local function CopyValue(value, copies)
	if type(value) ~= "table" then
		return value
	end
	local existing = copies[value]
	if existing ~= nil then
		return existing
	end
	local copy = {}
	copies[value] = copy
	-- The copy has the same entries whatever the order of the visit.
	for key, entry in next, value do
		copy[CopyValue(key, copies)] = CopyValue(entry, copies)
	end
	local metatable = getmetatable(value)
	return type(metatable) == "table" and setmetatable(copy, metatable) or copy
end

-- Table.Copy(t): a deep copy of `t`. Nested tables are copied too (a table that appears twice, or contains itself, is
-- copied once); other values are shared. The copies keep the metatables of the originals, but not a protected one: the
-- copy of one of the engine's tables is a plain table.
function Table.Copy(t, ...)
	if ... ~= nil then
		Fail("Table.Copy: takes at most 1 argument")
	end
	Arguments.Check(type(t) == "table", t, "Table.Copy", 1, "t", "a table")
	return CopyValue(t, {})
end

-- Table.Keys(t): the keys of `t` as an array, in SortedPairs order.
function Table.Keys(t, ...)
	if ... ~= nil then
		Fail("Table.Keys: takes at most 1 argument")
	end
	Arguments.Check(type(t) == "table", t, "Table.Keys", 1, "t", "a table")
	for key in next, t do
		local kind = type(key)
		if kind ~= "string" and kind ~= "number" and kind ~= "boolean" then
			Fail("Table.Keys: a key of type " .. kind .. " has no natural order")
		end
	end
	local keys = {}
	for key in SortedPairs(t) do
		keys[#keys + 1] = key
	end
	return keys
end

-- Table.Count(t): the number of entries of `t` (all keys, not only the sequence that `#` counts).
function Table.Count(t, ...)
	if ... ~= nil then
		Fail("Table.Count: takes at most 1 argument")
	end
	Arguments.Check(type(t) == "table", t, "Table.Count", 1, "t", "a table")
	local count = 0
	for _ in next, t do
		count = count + 1
	end
	return count
end

return Table
