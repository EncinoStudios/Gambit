#include "gbpch.h"

#include "Gambit/Scripting/Bindings/ArgumentTypes.h"

#include "Gambit/Scripting/ApiSignature.h"
#include "Gambit/Scripting/LuaBindings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <utility>

namespace Gambit
{
	namespace Bindings
	{
		std::vector<std::string_view> SplitArgumentType(std::string_view type)
		{
			std::vector<std::string_view> members;
			int depth = 0;
			bool quoted = false;
			size_t start = 0;
			for (size_t index = 0; index <= type.size(); ++index)
			{
				const char character = index < type.size() ? type[index] : '|';
				quoted = character == '"' ? !quoted : quoted;
				if (quoted && index < type.size())
				{
					continue;
				}
				if (character == '(' || character == '{' || character == '[' || character == '<')
				{
					++depth;
				}
				else if (
					character == ')' || character == '}' || character == ']'
					|| (character == '>' && index > 0 && type[index - 1] != '-')) // not the arrow "->"
				{
					--depth;
				}
				else if (character == '|' && (depth == 0 || index == type.size()))
				{
					std::string_view member = type.substr(start, index - start);
					while (member.starts_with(' '))
					{
						member.remove_prefix(1);
					}
					while (member.ends_with(' '))
					{
						member.remove_suffix(1);
					}
					members.push_back(member);
					start = index + 1;
				}
			}
			return members;
		}
	}

	namespace
	{
		enum class Kind : uint8_t
		{
			Any,
			Number,
			Integer,
			String,
			Boolean,
			Table,
			Function,
			Object, // a userdata of the engine, told by the __name of its metatable
			Unknown
		};

		// One member of a union type.
		struct Alternative
		{
			Kind Type = Kind::Unknown;
			std::string_view Object; // the __name of Kind::Object
			std::string Words;       // "a Vec3", as messages say it
		};

		std::string WithArticle(std::string_view name)
		{
			const bool vowel = !name.empty() && std::string_view("AEIOUaeiou").find(name.front()) != std::string::npos;
			return std::format("{} {}", vowel ? "an" : "a", name);
		}

		Alternative ParseAlternative(std::string_view type)
		{
			constexpr std::array<std::string_view, 11> Objects = { "Vec2",   "Vec3",      "Vec4",      "Quat",
				                                                   "Color",  "Mat4",      "Entity",    "World",
				                                                   "Random", "FieldSpec", "AudioSound" };
			constexpr std::array<std::string_view, 4> Codes = { "Key", "MouseButton", "GamepadButton", "GamepadAxis" };
			constexpr std::array<std::string_view, 7> Tables = {
				"SystemDefinition",    "TestDefinition", "StateMachineDefinition", "StateDefinition", "PhysicsShape",
				"PhysicsQueryOptions", "StateMachine"
			};
			const auto find = [type](const auto& names) -> std::string_view {
				const auto found = std::ranges::find(names, type);
				return found != names.end() ? *found : std::string_view();
			};
			if (type == "any")
			{
				return { Kind::Any, {}, "any value" };
			}
			if (type == "number")
			{
				return { Kind::Number, {}, "a number" };
			}
			if (type == "integer")
			{
				return { Kind::Integer, {}, "an integer" };
			}
			if (type == "string" || type.starts_with('"'))
			{
				return { Kind::String, {}, "a string" };
			}
			if (type == "ComponentName")
			{
				return { Kind::String, {}, "a ComponentName (a string)" };
			}
			if (type == "boolean")
			{
				return { Kind::Boolean, {}, "a boolean" };
			}
			if (type == "function" || type.starts_with("fun("))
			{
				return { Kind::Function, {}, "a function" };
			}
			if (type == "table" || type.starts_with('{') || type.starts_with("table<") || type.ends_with("[]"))
			{
				return { Kind::Table, {}, "a table" };
			}
			if (const std::string_view name = find(Tables); !name.empty())
			{
				return { Kind::Table, {}, WithArticle(name) + " (a table)" };
			}
			if (const std::string_view name = find(Codes); !name.empty())
			{
				return { Kind::Integer, {}, std::format("a {0} constant ({0}.<name>)", name) };
			}
			if (const std::string_view name = find(Objects); !name.empty())
			{
				return { Kind::Object, name, WithArticle(name) };
			}
			if (type == "TestContext")
			{
				return { Kind::Object, "TestContext", "a TestContext" };
			}
			if (type == "Component")
			{
				return { Kind::Object, "ComponentProxy", "a Component" };
			}
			return {};
		}

		std::vector<Alternative> ParseType(std::string_view type, bool* takesNil = nullptr)
		{
			std::vector<Alternative> alternatives;
			for (std::string_view member : Bindings::SplitArgumentType(type))
			{
				if (member.ends_with('?'))
				{
					member.remove_suffix(1);
					if (takesNil != nullptr)
					{
						*takesNil = true;
					}
				}
				alternatives.push_back(ParseAlternative(member));
			}
			return alternatives;
		}

		// Whether the value at `index` is of the type. Strict: Lua converts between strings and numbers only where the
		// binding library lets it, and the engine's own functions of the sandbox (`converts`, luaL_check*).
		bool Accepts(lua_State* lua, int index, const Alternative& alternative, bool converts)
		{
			const int type = lua_type(lua, index);
			switch (alternative.Type)
			{
				case Kind::Any:
					return true;
				case Kind::Number:
					return type == LUA_TNUMBER || (converts && lua_isnumber(lua, index) != 0);
				case Kind::Integer:
				{
					if (type != LUA_TNUMBER && !(converts && lua_isnumber(lua, index) != 0))
					{
						return false;
					}
					// A whole float counts: the engine's own functions take it, and the library's integer parameters,
					// which do not, are reported from what they refused.
					int whole = 0;
					lua_tointegerx(lua, index, &whole);
					return whole != 0;
				}
				case Kind::String:
					return type == LUA_TSTRING || (converts && type == LUA_TNUMBER);
				case Kind::Boolean:
					return type == LUA_TBOOLEAN;
				case Kind::Table:
					return type == LUA_TTABLE;
				case Kind::Function:
					return type == LUA_TFUNCTION;
				case Kind::Object:
					return type == LUA_TUSERDATA && GetLuaTypeName(lua, index) == WithArticle(alternative.Object);
				case Kind::Unknown:
					break;
			}
			return true; // nothing is known against it
		}

		bool AcceptsAny(lua_State* lua, int index, const std::vector<Alternative>& alternatives, bool converts)
		{
			return std::ranges::any_of(alternatives, [&](const Alternative& alternative) {
				return Accepts(lua, index, alternative, converts);
			});
		}

		// What a message says was given: "a string", "a Vec3", "nil".
		std::string DescribeGiven(lua_State* lua, int index)
		{
			const std::string name = GetLuaTypeName(lua, index);
			return lua_type(lua, index) == LUA_TUSERDATA || lua_isnoneornil(lua, index) ? name : WithArticle(name);
		}

		void AddWords(std::vector<std::string>& words, const std::vector<Alternative>& alternatives)
		{
			for (const Alternative& alternative : alternatives)
			{
				if (std::ranges::find(words, alternative.Words) == words.end())
				{
					words.push_back(alternative.Words);
				}
			}
		}

		std::string Join(const std::vector<std::string>& words)
		{
			std::string text;
			for (const std::string& word : words)
			{
				text += text.empty() ? "" : " or ";
				text += word;
			}
			return text;
		}

		// The stack index of the value that the binding library (sol2: "stack index 2, expected ...") or Lua's own
		// checks (luaL: "bad argument #1 to 'random' (number expected, got string)") refused, when the message is one
		// of those. Messages of bindings are not of these forms.
		std::optional<int> FindRefusedIndex(std::string_view message)
		{
			constexpr std::array<std::string_view, 2> Markers = { "stack index ", "bad argument #" };
			for (const std::string_view marker : Markers)
			{
				const size_t found = message.find(marker);
				if (found == std::string_view::npos
				    || (marker == Markers[1] && message.find(" expected, got ") == std::string_view::npos))
				{
					continue;
				}
				const std::string_view rest = message.substr(found + marker.size());
				int index = 0;
				if (std::from_chars(rest.data(), rest.data() + rest.size(), index).ec == std::errc() && index > 0)
				{
					return index;
				}
			}
			return std::nullopt;
		}

		// The parameter of a form that takes argument `position` (from 0), with "..." taking every one from its place.
		const ApiParameter* FindParameter(const ApiSignature& form, size_t position)
		{
			if (position < form.Parameters.size())
			{
				return &form.Parameters[position];
			}
			return !form.Parameters.empty() && form.Parameters.back().Name == "..." ? &form.Parameters.back() : nullptr;
		}

		// Whether the parameter takes the value at `index`, nil and absent ones included.
		bool Takes(lua_State* lua, int index, bool present, const ApiParameter& parameter, bool converts)
		{
			bool takesNil = parameter.Optional;
			const std::vector<Alternative> alternatives = ParseType(parameter.Type, &takesNil);
			if (!present || lua_isnil(lua, index))
			{
				return takesNil || std::ranges::any_of(alternatives, [](const Alternative& alternative) {
						   return alternative.Type == Kind::Any;
					   });
			}
			return AcceptsAny(lua, index, alternatives, converts);
		}

		// The first argument that a form does not take: its position from 0, or the number of given ones when it takes
		// them all. More arguments than the form has make it fail at its end.
		std::optional<size_t>
		FindFailure(lua_State* lua, const ApiSignature& form, size_t given, int objects, bool converts)
		{
			const size_t count = std::max(given, form.Parameters.size());
			for (size_t position = 0; position < count; ++position)
			{
				const ApiParameter* parameter = FindParameter(form, position);
				if (parameter == nullptr)
				{
					return form.Parameters.size();
				}
				if (position >= given && parameter->Name == "...")
				{
					break;
				}
				const int index = objects + static_cast<int>(position) + 1;
				if (!Takes(lua, index, position < given, *parameter, converts))
				{
					return position;
				}
			}
			return std::nullopt;
		}

		// Whether the parameter at `position` is followed by "...", as the first of "at least one" is.
		bool IsFirstOfList(const ApiSignature& form, size_t position)
		{
			return position + 2 == form.Parameters.size() && form.Parameters.back().Name == "...";
		}

		// An argument that is wrong: its position from 0 and the forms that say what it should be.
		struct Wrong
		{
			size_t Position = 0;
			std::vector<size_t> Forms;
		};

		// The first argument that no form takes; nothing when one form takes them all.
		std::optional<Wrong> FindWrongArgument(
			lua_State* lua, const std::vector<ApiSignature>& forms, size_t given, int objects, bool converts)
		{
			Wrong wrong;
			for (size_t index = 0; index < forms.size(); ++index)
			{
				const std::optional<size_t> failure = FindFailure(lua, forms[index], given, objects, converts);
				if (!failure.has_value())
				{
					return std::nullopt;
				}
				if (FindParameter(forms[index], *failure) == nullptr)
				{
					continue; // it takes fewer arguments: another form says what is wrong
				}
				// The form that took the most arguments is the one that was meant.
				if (wrong.Forms.empty() || *failure > wrong.Position)
				{
					wrong.Forms.clear();
					wrong.Position = *failure;
				}
				if (*failure == wrong.Position)
				{
					wrong.Forms.push_back(index);
				}
			}
			return wrong.Forms.empty() ? std::nullopt : std::optional<Wrong>(std::move(wrong));
		}

		// The argument that the library refused, when the signature can say what it should have been.
		std::optional<Wrong> FindRefusedArgument(
			lua_State* lua, const std::vector<ApiSignature>& forms, size_t position, size_t given, int objects,
			bool converts)
		{
			const int index = objects + static_cast<int>(position) + 1;
			Wrong wrong{ position, {} };
			bool taken = false;
			bool wholeNumberWanted = false;
			for (size_t form = 0; form < forms.size(); ++form)
			{
				if (const ApiParameter* parameter = FindParameter(forms[form], position))
				{
					wrong.Forms.push_back(form);
					wholeNumberWanted = wholeNumberWanted || parameter->Type == "integer";
					taken = taken || Takes(lua, index, position < given, *parameter, converts);
				}
			}
			// An integer parameter of the library takes no float, not even a whole one.
			const bool isFloat = lua_type(lua, index) == LUA_TNUMBER && lua_isinteger(lua, index) == 0;
			if (wrong.Forms.empty() || (taken && !(wholeNumberWanted && isFloat)))
			{
				return std::nullopt;
			}
			return wrong;
		}

		std::string DescribeAt(
			lua_State* lua, const ApiEntry& entry, const std::vector<ApiSignature>& forms,
			const std::vector<size_t>& chosen, size_t position, size_t given, int objects)
		{
			std::vector<std::string> words;
			std::string name;
			for (const size_t form : chosen)
			{
				if (const ApiParameter* parameter = FindParameter(forms[form], position))
				{
					AddWords(words, ParseType(parameter->Type));
					name = name.empty() && parameter->Name != "..." ? parameter->Name : name;
				}
			}
			const std::string argument = std::format(
				"{}: argument {}{}", entry.Name, position + 1, name.empty() ? "" : std::format(" ('{}')", name));
			const int index = objects + static_cast<int>(position) + 1;
			if (position >= given || lua_isnil(lua, index))
			{
				return std::format("{} is missing, it must be {}", argument, Join(words));
			}
			std::string got = DescribeGiven(lua, index);
			if (lua_type(lua, index) == LUA_TNUMBER && lua_isinteger(lua, index) == 0
			    && std::ranges::find(words, "an integer") != words.end())
			{
				lua_pushvalue(lua, index);
				got = std::format("the float {}", lua_tostring(lua, -1)); // "2.0", not "2"
				lua_pop(lua, 1);
			}
			return std::format("{} must be {}, got {}", argument, Join(words), got);
		}

		// The type whose method an entry is ("World" of "World:Spawn").
		std::string_view OwnerOf(const ApiEntry& entry)
		{
			return std::string_view(entry.Name).substr(0, entry.Name.find(':'));
		}
	}

	std::string GetLuaTypeName(lua_State* lua, int index)
	{
		if (lua_type(lua, index) != LUA_TUSERDATA)
		{
			return lua_isnone(lua, index) ? "nil" : luaL_typename(lua, index);
		}
		std::string name = "an object";
		if (lua_getmetatable(lua, index) != 0)
		{
			lua_pushliteral(lua, "__name");
			if (lua_rawget(lua, -2) == LUA_TSTRING)
			{
				// ScriptBindingContext::Finish names every type of the engine; sol2's own names are of C++ types.
				const std::string_view type = lua_tostring(lua, -1);
				if (!type.starts_with("sol."))
				{
					name = WithArticle(type);
				}
			}
			lua_pop(lua, 2);
		}
		return name;
	}

	namespace Bindings
	{
		bool IsKnownArgumentType(std::string_view type)
		{
			return std::ranges::none_of(
				ParseType(type), [](const Alternative& alternative) { return alternative.Type == Kind::Unknown; });
		}

		std::optional<std::string>
		DescribeArgumentError(lua_State* lua, const ApiEntry& entry, int given, int objects, std::string_view original)
		{
			// Lua's own checks (luaL) convert between strings and numbers; the sandbox's `math` functions use them.
			const bool converts = entry.Name.starts_with("math.");
			if (entry.Kind == ApiEntryKind::Method)
			{
				const Alternative self = ParseAlternative(OwnerOf(entry));
				if (given < 1 || !Accepts(lua, 1, self, false))
				{
					return std::format(
						"{}: call it with ':', not '.': its object must be {}, got {}", entry.Name, self.Words,
						given < 1 ? std::string("none") : DescribeGiven(lua, 1));
				}
			}
			const std::vector<ApiSignature> forms = GetApiForms(entry);
			const size_t arguments = static_cast<size_t>(std::max(given - objects, 0));
			// What the arguments are against the signature, and what the library refused. The first wrong argument is
			// the one to name; the library stops at the first that it checks itself, which may come later.
			std::optional<Wrong> wrong;
			if (!entry.OwnArgumentMessages)
			{
				wrong = FindWrongArgument(lua, forms, arguments, objects, converts);
			}
			const std::optional<int> refused = FindRefusedIndex(original);
			if (refused.has_value() && *refused > objects)
			{
				const size_t position = static_cast<size_t>(*refused - objects - 1);
				if (!wrong.has_value() || position < wrong->Position)
				{
					wrong = FindRefusedArgument(lua, forms, position, arguments, objects, converts);
				}
			}
			if (!wrong.has_value())
			{
				return std::nullopt;
			}
			// A constructor that counts its arguments says which numbers of them it takes.
			if (entry.Kind == ApiEntryKind::Type && original.ends_with(" arguments"))
			{
				return std::nullopt;
			}
			// "name at least one": the first of a list that goes on.
			if (arguments == wrong->Position && IsFirstOfList(forms[wrong->Forms[0]], wrong->Position))
			{
				return std::nullopt;
			}
			const size_t position = wrong->Position;
			const std::vector<size_t>& chosen = wrong->Forms;
			std::string message = DescribeAt(lua, entry, forms, chosen, position, arguments, objects);
			// `a.Dot(b)` passes b as the object: the argument after it is then missing.
			if (entry.Kind == ApiEntryKind::Method && position >= arguments && !forms[chosen[0]].Parameters.empty()
			    && forms[chosen[0]].Parameters[0].Type == OwnerOf(entry))
			{
				message += " (a method is called with ':')";
			}
			return message;
		}

		std::optional<std::string>
		DescribeOperatorError(lua_State* lua, const ApiEntry& type, std::string_view operation)
		{
			const std::string prefix = std::format("operator {}(", operation);
			for (const std::string& annotation : type.Annotations)
			{
				if (!annotation.starts_with(prefix))
				{
					continue;
				}
				const size_t close = annotation.find(')');
				const std::vector<Alternative> right =
					ParseType(std::string_view(annotation).substr(prefix.size(), close - prefix.size()));
				const Alternative self = ParseAlternative(type.Name);
				const std::string_view symbol = operation == "add" ? "+"
					: operation == "sub"                           ? "-"
					: operation == "mul"                           ? "*"
																   : "/";
				const bool leftIsSelf = Accepts(lua, 1, self, false);
				if (leftIsSelf && !AcceptsAny(lua, 2, right, false))
				{
					std::vector<std::string> words;
					AddWords(words, right);
					return std::format(
						"{} {}: the right operand must be {}, got {}", type.Name, symbol, Join(words),
						DescribeGiven(lua, 2));
				}
				if (leftIsSelf)
				{
					return std::nullopt;
				}
				// A number may stand on the left of a product ("2 * v") and nowhere else.
				const bool takesNumber = operation == "mul"
					&& std::ranges::any_of(right,
				                           [](const Alternative& member) { return member.Type == Kind::Number; });
				if (takesNumber && lua_type(lua, 1) == LUA_TNUMBER)
				{
					return std::nullopt;
				}
				return std::format(
					"{} {}: the left operand must be {}{}, got {}", type.Name, symbol, self.Words,
					takesNumber ? " or a number" : "", DescribeGiven(lua, 1));
			}
			return std::nullopt;
		}

		std::optional<std::string> DescribeAssignmentError(
			lua_State* lua, const ApiRegistry& api, std::string_view type, std::string_view original)
		{
			const bool isName = lua_type(lua, 2) == LUA_TSTRING;
			const std::string_view key = isName ? std::string_view(lua_tostring(lua, 2)) : std::string_view();
			const ApiEntry* entry = isName ? api.Find(std::format("{}.{}", type, key)) : nullptr;
			if (entry == nullptr || entry->Kind != ApiEntryKind::Property)
			{
				// The library's own words for what is not there; a type with its own __newindex says more.
				if (original.find("sol: ") == std::string_view::npos)
				{
					return std::nullopt;
				}
				return isName
					? std::format("{} has no property '{}' that could be written", type, key)
					: std::format("{}: its properties are named by strings, got {}", type, DescribeGiven(lua, 2));
			}
			if (original.find("readonly") != std::string_view::npos
			    || original.find("read-only") != std::string_view::npos)
			{
				return std::format("{} is read-only", entry->Name);
			}
			const std::string documented = ParseApiSignature(*entry).Type;
			const std::vector<Alternative> alternatives = ParseType(documented);
			if (AcceptsAny(lua, 3, alternatives, false) && !FindRefusedIndex(original).has_value())
			{
				return std::nullopt;
			}
			std::vector<std::string> words;
			AddWords(words, alternatives);
			return std::format("{} must be {}, got {}", entry->Name, Join(words), DescribeGiven(lua, 3));
		}
	}
}
