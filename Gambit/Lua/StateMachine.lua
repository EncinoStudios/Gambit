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

local next, type, getmetatable, setmetatable, tostring = next, type, getmetatable, setmetatable, tostring
local SortedPairs = require("Gambit.SortedPairs")
local Arguments = require("Gambit.Arguments")
local Support = require("Gambit.Support")
local Fail, IsComponent = Arguments.Fail, Support.IsComponent

local StateMachine = {}
local Machine = setmetatable({}, { __index = Support.MissingMember("StateMachine"), __metatable = false })
Machine.__index = Machine

local Keys = { Field = true, Initial = true, States = true }
local Callbacks = { Enter = true, Update = true, Exit = true }

-- Fails with `problem` unless every key of `t` is a string.
local function CheckNames(t, problem)
	for key in next, t do
		if type(key) ~= "string" then
			Fail(problem)
		end
	end
end

-- StateMachine.New{ Field = string, Initial = string, States = { [name] = { Enter?, Update?, Exit? } } }
function StateMachine.New(definition, ...)
	if ... ~= nil then
		Fail("StateMachine.New: takes at most 1 argument")
	end
	Arguments.Check(type(definition) == "table", definition, "StateMachine.New", 1, "definition",
		"a StateMachineDefinition (a table)")
	CheckNames(definition, "StateMachine.New: the keys of the definition are Field, Initial and States")
	for key in SortedPairs(definition) do
		if not Keys[key] then
			Fail("StateMachine.New: unknown key '" .. key .. "' (known keys: Field, Initial, States)")
		end
	end
	local field, initial, states = definition.Field, definition.Initial, definition.States
	if type(field) ~= "string" then
		Fail("StateMachine.New: Field must name the component field that holds the state")
	end
	if type(states) ~= "table" then
		Fail("StateMachine.New: States must be a table of states")
	end
	CheckNames(states, "StateMachine.New: States maps names to tables")
	for name, state in SortedPairs(states) do
		if name == "" or type(state) ~= "table" then
			Fail("StateMachine.New: States maps names to tables")
		end
		for callback, value in next, state do
			if not Callbacks[callback] or type(value) ~= "function" then
				Fail("StateMachine.New: the state " .. name .. " has an unknown entry: a state holds the functions " ..
					"Enter, Update and Exit")
			end
		end
	end
	if initial == nil or states[initial] == nil then
		Fail("StateMachine.New: Initial must name one of the states")
	end
	return setmetatable({ Field = field, Initial = initial, States = states }, Machine)
end

-- A method is called with ':': what `.` passes as the machine is something else.
local function CheckMachine(machine, name)
	if getmetatable(machine) ~= Machine then
		Fail(name .. ": call it with ':', not '.': its object must be a StateMachine, got " ..
			Arguments.Describe(machine))
	end
end

-- The state that the component holds. Anything with fields may hold one: a component or struct of an entity, or a table.
local function ReadState(machine, component, name, position)
	Arguments.Check(type(component) == "table" or IsComponent(component), component, name, position, "component",
		"a Component")
	return component[machine.Field]
end

-- `source` says where the name comes from, when it is not an argument.
local function FindState(machine, name, source)
	local state = machine.States[name]
	if state == nil then
		Fail("StateMachine: there is no state '" .. tostring(name) .. "'" .. (source or ""))
	end
	return state
end

-- Leaves the state `current` for the state `name`.
local function ChangeState(machine, entity, component, current, name, source)
	local state = FindState(machine, name, source)
	if current ~= "" then
		local exit = FindState(machine, current).Exit
		if exit ~= nil then
			exit(entity, component)
		end
	end
	component[machine.Field] = name
	if state.Enter ~= nil then
		state.Enter(entity, component)
	end
end

-- machine:Get(component): the current state, the initial one while the field is empty.
function Machine:Get(component, ...)
	CheckMachine(self, "StateMachine:Get")
	if ... ~= nil then
		Fail("StateMachine:Get: takes at most 1 argument")
	end
	local name = ReadState(self, component, "StateMachine:Get", 1)
	if name == "" then
		return self.Initial
	end
	return name
end

-- machine:Change(entity, component, name): leaves the current state (Exit), stores `name` and enters it (Enter).
function Machine:Change(entity, component, name, ...)
	CheckMachine(self, "StateMachine:Change")
	if ... ~= nil then
		Fail("StateMachine:Change: takes at most 3 arguments")
	end
	local current = ReadState(self, component, "StateMachine:Change", 2)
	Arguments.Check(type(name) == "string", name, "StateMachine:Change", 3, "state", "a string")
	ChangeState(self, entity, component, current, name)
end

-- machine:Update(entity, component, dt): enters the initial state while the field is empty, then calls Update of the
-- current state; a name that it returns is changed to.
function Machine:Update(entity, component, dt, ...)
	CheckMachine(self, "StateMachine:Update")
	if ... ~= nil then
		Fail("StateMachine:Update: takes at most 3 arguments")
	end
	if ReadState(self, component, "StateMachine:Update", 2) == "" then
		ChangeState(self, entity, component, "", self.Initial)
	end
	local current = component[self.Field]
	local update = FindState(self, current).Update
	if update ~= nil then
		local following = update(entity, component, dt)
		if following ~= nil then
			local source = ", which Update of the state '" .. current .. "' returned"
			if type(following) ~= "string" then
				Fail("StateMachine:Update: Update of the state '" .. current .. "' must return the name of a state or " ..
					"nothing, got " .. Arguments.Describe(following))
			end
			ChangeState(self, entity, component, component[self.Field], following, source)
		end
	end
end

return StateMachine
