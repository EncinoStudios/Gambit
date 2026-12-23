#pragma once

/* Gambit's configuration of the Lua VM (D-041). lua.h includes this header through LUA_USER_H in every translation unit
   that uses Lua, the Lua library itself included (it is compiled as C++, D-091), so all of them agree. What macros
   cannot configure is changed by ThirdParty/patches/lua.patch (D-064), which calls the functions declared here. */

#include <stddef.h>

struct lua_State;

/* ---- Determinism (D-011): each setting removes a source of non-determinism from the VM ---- */

/* The float exponentiation of the `^` operator. The platform's pow differs in the last bit between C libraries, so the
   engine implements this with DMath::Pow (Scripting/Bindings/MathLibrary.cpp). */
double gb_lua_pow(double base, double exponent);

/* The VM calls luai_numpow for every float `^`. */
#define luai_numpow(L, a, b) ((void)(L), gb_lua_pow((a), (b)))

/* The seed of the string hash: fixed instead of derived from the clock and from addresses, so that the order in which
   `next` and `pairs` visit string keys is the same in every run of the same build. */
#define luai_makeseed(L) ((void)(L), 0x47616D62u)

/* table.sort randomizes its pivots from the clock when a partition of a large array is badly unbalanced; a constant
   keeps the order of elements that compare equal (the sort is not stable) the same in every run. */
#define l_randomizePivot() 0x9E3779B9u

/* What "%p" gives in lua_pushfstring, which tostring uses for values without a name ("table: 0x55..."): an address
   would differ between runs, and a script could store it. */
#undef lua_pointer2str
#define lua_pointer2str(buffer, size, pointer) ((void)(pointer), l_sprintf(buffer, size, "%s", "(address hidden)"))

/* ---- Diagnostics ---- */

/* How much of a script's path error messages and tracebacks show. Lua's 60 characters cut the paths of nested
   directories ("...ts/Combat/Weapons/Sword.lua:12:"), and a cut path names no file: tools could not open it, and the
   location of an error could not be compared with a script's path. */
#undef LUA_IDSIZE
#define LUA_IDSIZE 512

/* ---- Limits (D-064), implemented by ScriptEngine.cpp ---- */

/* The watchdog's unit of work is one VM instruction. The library functions that loop in C report their work with these,
   a unit for what takes about as long as an instruction, so that a script cannot run for longer in one instruction than
   the budget of its call allows. Both do nothing outside calls from the engine. */

/* Adds work, and raises the watchdog's error when the budget is spent. */
void gb_lua_count_work(lua_State* L, size_t units);
/* Adds work where no error may be raised: the error comes with the next instruction. A caller that does not know the
   state passes null, and the first one up the stack that does adds that work with a call of zero units. */
void gb_lua_note_work(lua_State* L, size_t units);
/* Adds the work of the full garbage collection that Lua is about to run because the memory limit refused a block. */
void gb_lua_note_collection(lua_State* L);

/* Throwing and catching a C++ exception, which is how Lua raises errors and yields (D-091), in units of work. */
#define GB_LUA_THROW_WORK 300

/* What the engine and sol2 call instead of four functions of the Lua API. sol2 takes registry references and stack
   space and words its type errors in noexcept functions, where the exception of a memory error would end the process:
   these are exempt from the memory limit. Reading a string counts as work in proportion to its length, for what the
   reader does with it. */
#if !defined(LUA_CORE) && !defined(LUA_LIB)
int gb_lua_ref(lua_State* L, int table);
void gb_lua_checkstack(lua_State* L, int size, const char* message);
const char* gb_lua_pushfstring(lua_State* L, const char* format, ...);
const char* gb_lua_tolstring(lua_State* L, int index, size_t* size);
#	define luaL_ref(L, table) gb_lua_ref((L), (table))
#	define luaL_checkstack(L, size, message) gb_lua_checkstack((L), (size), (message))
#	define lua_pushfstring(L, ...) gb_lua_pushfstring((L), __VA_ARGS__)
#	define lua_tolstring(L, index, size) gb_lua_tolstring((L), (index), (size))
#endif
