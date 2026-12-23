#include "gbpch.h"

#include "Gambit/Scripting/ApiRegistry.h"
#include "Gambit/Scripting/Bindings/CoreBindings.h"

// The engine Lua library (Gambit/Lua) is Lua code that every script engine loads; its documentation lives here.

namespace Gambit::Bindings
{
	void RegisterLibraryApi(ApiRegistry& registry)
	{
		const auto document = [&](std::string_view name, ApiEntryKind kind, std::string_view signature,
		                          std::string_view description, std::string_view example) {
			registry.Document(ApiEntry{
				.Name = std::string(name),
				.Kind = kind,
				.Signature = std::string(signature),
				.Description = std::string(description),
				.Example = std::string(example),
				.Module = "Library",
			});
		};

		document(
			"SortedPairs", ApiEntryKind::Function,
			"SortedPairs(t: table, compare?: fun(a: any, b: any): boolean) -> iterator",
			"Iterates the entries of a table in a deterministic order: keys by type (booleans, numbers, strings), then "
			"by value, or by `compare`. Use it instead of pairs whenever the order matters (D-011). Also "
			"require(\"Gambit.SortedPairs\").",
			"for name, score in SortedPairs(scores) do print(name, score) end");
		document(
			"StateMachine", ApiEntryKind::Table, "StateMachine",
			"State machines that keep the current state in a string field of a component. Also "
			"require(\"Gambit.StateMachine\").",
			"local Door = StateMachine.New({ Field = \"State\", Initial = \"Closed\", States = states })");
		document(
			"StateMachine.New", ApiEntryKind::Function,
			"StateMachine.New(definition: StateMachineDefinition) -> StateMachine",
			"A machine from { Field, Initial, States = { Name = { Enter?, Update?, Exit? } } }. Enter and Exit take "
			"(entity, component), Update also dt and may return the name of the next state.",
			"local Door = StateMachine.New(definition)");
		document(
			"StateMachineDefinition", ApiEntryKind::Type, "StateMachineDefinition", "What StateMachine.New takes.",
			"{ Field = \"State\", Initial = \"Closed\", States = { Closed = {}, Open = {} } }");
		document(
			"StateMachineDefinition.Field", ApiEntryKind::Property, "StateMachineDefinition.Field: string",
			"The field of the component that holds the state (a String).", "Field = \"State\"");
		document(
			"StateMachineDefinition.Initial", ApiEntryKind::Property, "StateMachineDefinition.Initial: string",
			"The state that an empty field stands for.", "Initial = \"Closed\"");
		document(
			"StateMachineDefinition.States", ApiEntryKind::Property,
			"StateMachineDefinition.States: table<string, StateDefinition>", "The states by name.",
			"States = { Closed = {}, Open = {} }");
		document(
			"StateDefinition", ApiEntryKind::Type, "StateDefinition",
			"One state of a state machine: what happens when it begins, on every update and when it ends.",
			"Closed = { Update = function(entity, door, dt) if door.Triggered then return \"Open\" end end }");
		document(
			"StateDefinition.Enter", ApiEntryKind::Property,
			"StateDefinition.Enter?: fun(entity: Entity, component: any)", "Runs when the state begins.",
			"Enter = function(entity, door) door.Opened = door.Opened + 1 end");
		document(
			"StateDefinition.Update", ApiEntryKind::Property,
			"StateDefinition.Update?: fun(entity: Entity, component: any, dt: number): string?",
			"Runs on every StateMachine:Update; returns the name of the next state, or nil to stay.",
			"Update = function(entity, door, dt) return door.Triggered and \"Open\" or nil end");
		document(
			"StateDefinition.Exit", ApiEntryKind::Property,
			"StateDefinition.Exit?: fun(entity: Entity, component: any)", "Runs when the state ends.",
			"Exit = function(entity, door) door.Triggered = false end");
		document(
			"StateMachine:Update", ApiEntryKind::Method,
			"StateMachine:Update(entity: any, component: Component, dt: any)",
			"Enters the initial state while the field is empty, then runs the current state's Update. `entity` and "
			"`dt` "
			"(usually the entity and the time step) are handed to the callbacks as they are.",
			"Door:Update(entity, door, dt)");
		document(
			"StateMachine:Change", ApiEntryKind::Method,
			"StateMachine:Change(entity: any, component: Component, state: string)",
			"Exits the current state, stores the new one and enters it. `entity` (usually the entity) is handed to the "
			"callbacks as it is.",
			"Door:Change(entity, door, \"Open\")");
		document(
			"StateMachine:Get", ApiEntryKind::Method, "StateMachine:Get(component: Component) -> string",
			"The current state (the initial one while the field is empty).", "if Door:Get(door) == \"Open\" then end");
		document(
			"Table", ApiEntryKind::Table, "Table", "Helpers for plain-data tables. Also require(\"Gambit.Table\").",
			"local copy = Table.Copy(settings)");
		document(
			"Table.Copy", ApiEntryKind::Function, "Table.Copy(t: table) -> table",
			"A deep copy: nested tables are copied (shared and cyclic ones once), metatables kept, other values "
			"shared.",
			"local copy = Table.Copy(defaults)");
		document(
			"Table.Keys", ApiEntryKind::Function, "Table.Keys(t: table) -> any[]",
			"The keys as an array, in SortedPairs order.", "for _, key in ipairs(Table.Keys(t)) do print(key) end");
		document(
			"Table.Count", ApiEntryKind::Function, "Table.Count(t: table) -> integer",
			"The number of entries, all keys counted (# counts only the sequence).",
			"local n = Table.Count(inventory)");
	}
}
