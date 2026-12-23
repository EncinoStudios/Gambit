-- StateMachine: a state machine whose current state is a string field of a component, so that it is part of the world
-- state (saved, hashed, inspectable) like everything gameplay remembers. The machine itself only describes the states
-- and is made once, while the scripts load.
--
--   local Door = StateMachine.New({
--       Field = "State",            -- the field of the component (a String)
--       Initial = "Closed",
--       States = {
--           Closed = { Update = function(entity, door, dt) if door.Triggered then return "Open" end end },
--           Open = { Enter = function(entity, door) ... end, Exit = function(entity, door) ... end },
--       },
--   })
--   Door:Update(entity, entity:Get("Door"), dt)

local type, error, setmetatable, tostring = type, error, setmetatable, tostring
local SortedPairs = require("Gambit.SortedPairs")

local StateMachine = {}
local Machine = {}
Machine.__index = Machine

local Keys = { Field = true, Initial = true, States = true }
local Callbacks = { Enter = true, Update = true, Exit = true }

-- StateMachine.New{ Field = string, Initial = string, States = { [name] = { Enter?, Update?, Exit? } } }
function StateMachine.New(definition, ...)
	if ... ~= nil then
		error("StateMachine.New: takes at most 1 argument", 2)
	end
	if type(definition) ~= "table" then
		error("StateMachine.New: expected a table, got " .. type(definition), 2)
	end
	for key in SortedPairs(definition) do
		if not Keys[key] then
			error("StateMachine.New: unknown key '" .. tostring(key) .. "' (known keys: Field, Initial, States)", 2)
		end
	end
	local field, initial, states = definition.Field, definition.Initial, definition.States
	if type(field) ~= "string" then
		error("StateMachine.New: Field must name the component field that holds the state", 2)
	end
	if type(states) ~= "table" then
		error("StateMachine.New: States must be a table of states", 2)
	end
	for name, state in SortedPairs(states) do
		if type(name) ~= "string" or name == "" or type(state) ~= "table" then
			error("StateMachine.New: States maps names to tables", 2)
		end
		for callback, value in SortedPairs(state) do
			if not Callbacks[callback] or type(value) ~= "function" then
				error("StateMachine.New: the state " .. name .. " has an unknown entry: a state holds the functions " ..
					"Enter, Update and Exit", 2)
			end
		end
	end
	if states[initial] == nil then
		error("StateMachine.New: Initial must name one of the states", 2)
	end
	return setmetatable({ Field = field, Initial = initial, States = states }, Machine)
end

local function FindState(machine, name)
	local state = machine.States[name]
	if state == nil then
		error("StateMachine: there is no state '" .. name .. "'", 3)
	end
	return state
end

-- machine:Get(component): the current state, the initial one while the field is empty.
function Machine:Get(component, ...)
	if ... ~= nil then
		error("StateMachine:Get: takes at most 1 argument", 2)
	end
	local name = component[self.Field]
	if name == "" then
		return self.Initial
	end
	return name
end

-- machine:Change(entity, component, name): leaves the current state (Exit), stores `name` and enters it (Enter).
function Machine:Change(entity, component, name, ...)
	if ... ~= nil then
		error("StateMachine:Change: takes at most 3 arguments", 2)
	end
	local state = FindState(self, name)
	local current = component[self.Field]
	if current ~= "" then
		local exit = FindState(self, current).Exit
		if exit ~= nil then
			exit(entity, component)
		end
	end
	component[self.Field] = name
	if state.Enter ~= nil then
		state.Enter(entity, component)
	end
end

-- machine:Update(entity, component, dt): enters the initial state while the field is empty, then calls Update of the
-- current state; a name that it returns is changed to.
function Machine:Update(entity, component, dt, ...)
	if ... ~= nil then
		error("StateMachine:Update: takes at most 3 arguments", 2)
	end
	if component[self.Field] == "" then
		self:Change(entity, component, self.Initial)
	end
	local update = FindState(self, component[self.Field]).Update
	if update ~= nil then
		local following = update(entity, component, dt)
		if following ~= nil then
			self:Change(entity, component, following)
		end
	end
end

return StateMachine
