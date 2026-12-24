# Third-party dependencies (D-003). Sources are pinned git submodules and are never edited (AGENTS.md section 7);
# patches and configuration live here. Every target below builds with warnings disabled.
#
# Wired now: glm, doctest, nlohmann_json, EnTT, glfw, xxhash, lz4, monocypher, stb, cgltf, mikktspace, Vulkan-Headers,
# NVRHI, glslang, Lua, sol2, JoltPhysics, miniaudio, libogg, libvorbis.
# The remaining submodules (see ThirdParty/README.md) are wired by the task that first needs them.

set(GB_THIRDPARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
find_package(Threads REQUIRED)

# Fails early with an actionable message when a submodule has not been checked out.
function(gambit_require_submodule name sentinel)
    if(NOT EXISTS "${GB_THIRDPARTY_DIR}/${name}/${sentinel}")
        message(FATAL_ERROR
            "ThirdParty/${name} is missing. Run: git submodule update --init --recursive")
    endif()
endfunction()

# Suppress every warning of a third-party target that is compiled from source.
function(gambit_silence_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()

# Header-only dependency: an INTERFACE target whose include directory is a SYSTEM one, so that its headers do not
# produce warnings in first-party code either.
function(gambit_header_only_library target alias name include_dir sentinel)
    gambit_require_submodule(${name} ${sentinel})
    add_library(${target} INTERFACE)
    target_include_directories(${target} SYSTEM INTERFACE "${GB_THIRDPARTY_DIR}/${name}/${include_dir}")
    add_library(${alias} ALIAS ${target})
endfunction()

gambit_header_only_library(gb_glm glm::glm glm "." glm/glm.hpp)
gambit_header_only_library(gb_doctest doctest::doctest doctest "." doctest/doctest.h)
# doctest forward-declares std::ostream instead of including <ostream> unless it recognises libc++, so under MSVC a
# CHECK that stringifies a std::string_view (ToString(...) == "x") fails with C2027 in every test file that does not
# happen to include <sstream>/<fstream>. Always include the standard headers, as libc++ already gets automatically.
target_compile_definitions(gb_doctest INTERFACE DOCTEST_CONFIG_USE_STD_HEADERS)
gambit_header_only_library(gb_nlohmann_json nlohmann_json::nlohmann_json nlohmann_json include include/nlohmann/json.hpp)
gambit_header_only_library(gb_entt EnTT::EnTT entt src src/entt/entt.hpp)
gambit_header_only_library(gb_stb stb::stb stb "." stb_image.h)
# The lookup textures of SMAA as C arrays; its shader is included by the engine's (GambitShaders.cmake).
gambit_header_only_library(gb_smaa smaa::smaa smaa Textures Textures/AreaTex.h)
# All engine IO goes through the VFS (D-014): images are decoded from and encoded to memory, never via stdio. The engine
# compiles the single implementation translation unit (Gambit/src/Gambit/RHI/Internal/StbImage.cpp).
target_compile_definitions(gb_stb INTERFACE STBI_NO_STDIO STBI_WRITE_NO_STDIO)

# cgltf: header-only glTF 2.0 parser. The engine compiles the implementation once (Renderer/Internal/Cgltf.cpp) and
# hands it files read through the VFS (D-014), never paths to open.
gambit_header_only_library(gb_cgltf cgltf::cgltf cgltf "." cgltf.h)

# MikkTSpace: the reference tangent space generator (zlib) that normal maps baked by DCC tools assume (glTF requires it
# for meshes without tangents). A single C file.
gambit_require_submodule(mikktspace mikktspace.c)
add_library(gb_mikktspace STATIC "${GB_THIRDPARTY_DIR}/mikktspace/mikktspace.c")
target_include_directories(gb_mikktspace SYSTEM PUBLIC "${GB_THIRDPARTY_DIR}/mikktspace")
gambit_silence_warnings(gb_mikktspace)
add_library(mikktspace::mikktspace ALIAS gb_mikktspace)

# GLFW: static, no examples/tests/docs, no install rules. The engine talks to Vulkan, never OpenGL.
gambit_require_submodule(glfw CMakeLists.txt)
set(BUILD_SHARED_LIBS OFF)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(glfw EXCLUDE_FROM_ALL)
gambit_silence_warnings(glfw)
target_compile_definitions(glfw INTERFACE GLFW_INCLUDE_NONE)
target_include_directories(glfw SYSTEM INTERFACE "${GB_THIRDPARTY_DIR}/glfw/include")
add_library(glfw::glfw ALIAS glfw)

# xxHash: the library part only (the xxhsum CLI is GPL and is not built).
gambit_require_submodule(xxHash xxhash.c)
add_library(gb_xxhash STATIC "${GB_THIRDPARTY_DIR}/xxHash/xxhash.c")
target_include_directories(gb_xxhash SYSTEM PUBLIC "${GB_THIRDPARTY_DIR}/xxHash")
gambit_silence_warnings(gb_xxhash)
add_library(xxhash::xxhash ALIAS gb_xxhash)

# LZ4: lib/ only (BSD-2-Clause). lz4frame.c needs the older xxhash copy in lz4/lib; like LZ4's own build, its
# symbols are prefixed (LZ4_XXH*) so they never clash with gb_xxhash. Consumers only see LZ4's public headers, copied
# to the build tree, so that <xxhash.h> always resolves to xxHash itself whatever the link order.
gambit_require_submodule(lz4 lib/lz4.c)
add_library(gb_lz4 STATIC
    "${GB_THIRDPARTY_DIR}/lz4/lib/lz4.c"
    "${GB_THIRDPARTY_DIR}/lz4/lib/lz4hc.c"
    "${GB_THIRDPARTY_DIR}/lz4/lib/lz4frame.c"
    "${GB_THIRDPARTY_DIR}/lz4/lib/xxhash.c")
target_compile_definitions(gb_lz4 PRIVATE XXH_NAMESPACE=LZ4_)
set(GB_LZ4_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/lz4/include")
foreach(GB_LZ4_HEADER lz4.h lz4hc.h lz4frame.h lz4frame_static.h)
    configure_file("${GB_THIRDPARTY_DIR}/lz4/lib/${GB_LZ4_HEADER}" "${GB_LZ4_INCLUDE_DIR}/${GB_LZ4_HEADER}" COPYONLY)
endforeach()
target_include_directories(gb_lz4 PRIVATE "${GB_THIRDPARTY_DIR}/lz4/lib")
target_include_directories(gb_lz4 SYSTEM INTERFACE "${GB_LZ4_INCLUDE_DIR}")
gambit_silence_warnings(gb_lz4)
add_library(lz4::lz4 ALIAS gb_lz4)

# Monocypher plus its optional SHA-512/Ed25519-compatible module (D-070 signs manifests with Ed25519).
gambit_require_submodule(Monocypher src/monocypher.c)
add_library(gb_monocypher STATIC
    "${GB_THIRDPARTY_DIR}/Monocypher/src/monocypher.c"
    "${GB_THIRDPARTY_DIR}/Monocypher/src/optional/monocypher-ed25519.c")
target_include_directories(gb_monocypher SYSTEM PUBLIC
    "${GB_THIRDPARTY_DIR}/Monocypher/src"
    "${GB_THIRDPARTY_DIR}/Monocypher/src/optional")
gambit_silence_warnings(gb_monocypher)
add_library(monocypher::monocypher ALIAS gb_monocypher)

# Vulkan-Headers v1.4.352, the tag NVRHI main is tested with (see ThirdParty/README.md). Headers only: Vulkan is loaded
# at run time through the Vulkan-Hpp dynamic dispatcher (D-030), and VK_NO_PROTOTYPES keeps any link-time use of the
# loader out. The Vulkan-Hpp configuration must be identical in every translation unit that includes vulkan.hpp
# (NVRHI's and the engine's), otherwise the inline functions of both differ (an ODR violation), so it is set here once.
gambit_require_submodule(Vulkan-Headers include/vulkan/vulkan.hpp)
add_library(gb_vulkan_headers INTERFACE)
target_include_directories(gb_vulkan_headers SYSTEM INTERFACE "${GB_THIRDPARTY_DIR}/Vulkan-Headers/include")
target_compile_definitions(gb_vulkan_headers INTERFACE VK_NO_PROTOTYPES VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1)
# vk::detail::DynamicLoader uses dlopen.
target_link_libraries(gb_vulkan_headers INTERFACE ${CMAKE_DL_LIBS})
add_library(Vulkan::Headers ALIAS gb_vulkan_headers)

# NVRHI: static libraries, Vulkan backend and validation layer only, no install rules, nothing fetched at configure time.
gambit_require_submodule(nvrhi CMakeLists.txt)
set(NVRHI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(NVRHI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NVRHI_INSTALL OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_VULKAN ON CACHE BOOL "" FORCE)
set(NVRHI_WITH_VALIDATION ON CACHE BOOL "" FORCE)
set(NVRHI_WITH_DX11 OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_DX12 OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_NVAPI OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_RTXMU OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_AFTERMATH OFF CACHE BOOL "" FORCE)
set(NVRHI_FETCH_VULKAN_HEADERS OFF CACHE BOOL "" FORCE)
add_subdirectory(nvrhi EXCLUDE_FROM_ALL)
gambit_silence_warnings(nvrhi)
gambit_silence_warnings(nvrhi_vk)
# The public headers are part of the engine's RHI API; as SYSTEM headers they do not trip first-party warnings.
target_include_directories(nvrhi SYSTEM INTERFACE "${GB_THIRDPARTY_DIR}/nvrhi/include")
# nvrhi_vk uses the common code in nvrhi (state tracking, utils) but does not declare it; static link order needs it.
target_link_libraries(nvrhi_vk PUBLIC nvrhi)

# glslang: only the standalone compiler, used at build time by gb_add_shaders (D-031). No optimizer (ENABLE_OPT=OFF, so
# SPIRV-Tools is not needed), no HLSL front end, no tests or install rules. Its build generates a header with Python 3.
gambit_require_submodule(glslang CMakeLists.txt)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_SPIRV ON CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES ON CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_JS OFF CACHE BOOL "" FORCE)
set(ENABLE_PCH ${GB_USE_PCH} CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(glslang EXCLUDE_FROM_ALL)
foreach(GB_GLSLANG_TARGET glslang glslang-standalone glslang-default-resource-limits SPIRV MachineIndependent
        GenericCodeGen OSDependent)
    if(TARGET ${GB_GLSLANG_TARGET})
        gambit_silence_warnings(${GB_GLSLANG_TARGET})
    endif()
endforeach()
# A build tool, not a product: keep it out of bin/ (which holds what ships).
set_target_properties(glslang-standalone PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")

# Lua 5.4 (D-041): the core and the standard libraries the script sandbox opens (base, coroutine, math, string, table,
# utf8), compiled as C++ (D-091): Lua then raises errors by throwing, so that the C++ frames between an error and its
# protected call are unwound (built as C it would longjmp over their destructors). The io, os, debug and package
# libraries, linit.c (luaL_openlibs) and the stand-alone programs are left out: scripts never get them.
#
# Gambit's configuration of the VM (a fixed string hash seed and table.sort pivot, DMath behind the `^` operator, the
# watchdog's accounting) is the header Gambit/Scripting/LuaUser.h, which lua.h includes through LUA_USER_H in every
# translation unit that uses Lua, so the library and the engine agree on it. What a header cannot configure is changed
# by patches/lua.patch (D-064), which explains itself.
gambit_require_submodule(lua lua.h)
gambit_patched_sources(GB_LUA_DIR "${GB_THIRDPARTY_DIR}/lua" "${CMAKE_CURRENT_SOURCE_DIR}/patches/lua.patch" "*.c" "*.h")
set(GB_LUA_SOURCES
    lapi.c lauxlib.c lbaselib.c lcode.c lcorolib.c lctype.c ldebug.c ldo.c ldump.c lfunc.c lgc.c llex.c lmathlib.c
    lmem.c lobject.c lopcodes.c lparser.c lstate.c lstring.c lstrlib.c ltable.c ltablib.c ltm.c lundump.c lutf8lib.c
    lvm.c lzio.c)
list(TRANSFORM GB_LUA_SOURCES PREPEND "${GB_LUA_DIR}/")
set_source_files_properties(${GB_LUA_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(gb_lua STATIC ${GB_LUA_SOURCES})
set_target_properties(gb_lua PROPERTIES LINKER_LANGUAGE CXX)
target_compile_features(gb_lua PRIVATE cxx_std_20)
target_include_directories(gb_lua SYSTEM PUBLIC "${GB_LUA_DIR}")
# LuaUser.h lives with the engine; consumers of Lua find it through the engine's own include directory.
target_include_directories(gb_lua PRIVATE "${PROJECT_SOURCE_DIR}/Gambit/src")
target_compile_definitions(gb_lua PUBLIC
    "LUA_USER_H=\"Gambit/Scripting/LuaUser.h\""
    $<$<PLATFORM_ID:Linux>:LUA_USE_LINUX>
    $<$<PLATFORM_ID:Darwin>:LUA_USE_MACOSX>)
gambit_silence_warnings(gb_lua)
add_library(lua::lua ALIAS gb_lua)

# sol2 v3.5 (header-only) on top of gb_lua, which is C++ (SOL_USING_CXX_LUA: the Lua headers without extern "C", and no
# catch-all in its trampolines, which would swallow Lua's own exception). sol2 catches std::exception where Lua calls
# into C++ and turns it into a Lua error (D-041). Every configuration checks everything (SOL_ALL_SAFETIES_ON): what a
# script may pass must not depend on the configuration (D-138). sol2 never prints: the engine reports script errors
# itself.
gambit_header_only_library(gb_sol2 sol2::sol2 sol2 include include/sol/sol.hpp)
target_link_libraries(gb_sol2 INTERFACE gb_lua)
target_compile_definitions(gb_sol2 INTERFACE
    SOL_LUA_VERSION=504
    SOL_USING_CXX_LUA=1
    SOL_PRINT_ERRORS=0
    SOL_ALL_SAFETIES_ON=1)

# Jolt Physics v5.6 (D-040), the library part only: no samples, compute shaders, object streams, profiler or debug
# renderer (the engine draws its own collider outlines). Every define and instruction set flag is PUBLIC: a file that
# includes Jolt headers must be compiled exactly like Jolt itself, or the two disagree about layouts and inline code.
gambit_require_submodule(JoltPhysics Jolt/Jolt.h)
file(GLOB_RECURSE GB_JOLT_SOURCES CONFIGURE_DEPENDS "${GB_THIRDPARTY_DIR}/JoltPhysics/Jolt/*.cpp")
list(FILTER GB_JOLT_SOURCES EXCLUDE REGEX "/Jolt/(Compute|Shaders)/|/Jolt/ObjectStream/ObjectStream")
add_library(gb_jolt STATIC ${GB_JOLT_SOURCES})
target_include_directories(gb_jolt SYSTEM PUBLIC "${GB_THIRDPARTY_DIR}/JoltPhysics")
target_compile_features(gb_jolt PUBLIC cxx_std_17)
# Deterministic across compilers, platforms and thread counts (D-011).
target_compile_definitions(gb_jolt PUBLIC
    JPH_CROSS_PLATFORM_DETERMINISTIC
    JPH_OBJECT_LAYER_BITS=16
    $<$<CONFIG:Debug>:JPH_ENABLE_ASSERTS>)

# x86-64 is built for SSE4.2 (D-104); other architectures need no flags (arm64 always has NEON).
set(GB_JOLT_ARCHITECTURE "${CMAKE_SYSTEM_PROCESSOR}")
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(GB_JOLT_ARCHITECTURE "${CMAKE_OSX_ARCHITECTURES}")
endif()
if(GB_JOLT_ARCHITECTURE MATCHES "^(x86_64|AMD64|amd64|x64)$")
    target_compile_definitions(gb_jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)
    if(NOT MSVC)
        target_compile_options(gb_jolt PUBLIC -msse4.2 -mpopcnt)
    endif()
endif()
if(MSVC)
    target_compile_options(gb_jolt PUBLIC /fp:precise)
else()
    target_compile_options(gb_jolt PUBLIC -ffp-contract=off)
endif()
target_link_libraries(gb_jolt PUBLIC Threads::Threads)
gambit_silence_warnings(gb_jolt)
add_library(Jolt::Jolt ALIAS gb_jolt)

# miniaudio (D-158, D-160): the library in one translation unit (miniaudio.c), with only what the engine uses: the
# devices, the engine with its node graph and the WAV, FLAC and MP3 decoders. The defines are PUBLIC: they change the
# types that miniaudio.h declares. Only the Audio module includes the header. The platform's sound libraries are loaded
# at run time (ALSA, PulseAudio, Core Audio), so nothing but the C runtime is linked.
# patches/miniaudio.patch (D-161) keeps dr_flac inside its buffers on damaged files; it explains itself.
gambit_require_submodule(miniaudio miniaudio.h)
gambit_patched_sources(GB_MINIAUDIO_DIR "${GB_THIRDPARTY_DIR}/miniaudio"
    "${CMAKE_CURRENT_SOURCE_DIR}/patches/miniaudio.patch" "miniaudio.c" "miniaudio.h")
add_library(gb_miniaudio STATIC "${GB_MINIAUDIO_DIR}/miniaudio.c")
target_include_directories(gb_miniaudio SYSTEM PUBLIC "${GB_MINIAUDIO_DIR}")
target_compile_definitions(gb_miniaudio PUBLIC MA_NO_ENCODING MA_NO_GENERATION MA_NO_RESOURCE_MANAGER)
# POSIX functions that strict C11 does not declare.
set_target_properties(gb_miniaudio PROPERTIES C_EXTENSIONS ON)
target_link_libraries(gb_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} $<$<PLATFORM_ID:Linux>:m>)
gambit_silence_warnings(gb_miniaudio)
add_library(miniaudio::miniaudio ALIAS gb_miniaudio)

# libogg and libvorbis (D-160), the decoding parts only: no encoder, no examples, no install rules. Their own CMake
# files look for installed packages, so the targets are defined here. ogg/config_types.h is what libogg's configure step
# would write: the fixed-width types of <stdint.h>.
gambit_require_submodule(ogg include/ogg/ogg.h)
set(GB_OGG_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/ogg/include")
set(INCLUDE_INTTYPES_H 0)
set(INCLUDE_STDINT_H 1)
set(INCLUDE_SYS_TYPES_H 0)
set(SIZE16 int16_t)
set(USIZE16 uint16_t)
set(SIZE32 int32_t)
set(USIZE32 uint32_t)
set(SIZE64 int64_t)
set(USIZE64 uint64_t)
configure_file("${GB_THIRDPARTY_DIR}/ogg/include/ogg/config_types.h.in" "${GB_OGG_INCLUDE_DIR}/ogg/config_types.h" @ONLY)
add_library(gb_ogg STATIC "${GB_THIRDPARTY_DIR}/ogg/src/bitwise.c" "${GB_THIRDPARTY_DIR}/ogg/src/framing.c")
target_include_directories(gb_ogg SYSTEM PUBLIC "${GB_THIRDPARTY_DIR}/ogg/include" "${GB_OGG_INCLUDE_DIR}")
gambit_silence_warnings(gb_ogg)
add_library(ogg::ogg ALIAS gb_ogg)

gambit_require_submodule(vorbis lib/vorbisfile.c)
set(GB_VORBIS_SOURCES
    analysis.c bitrate.c block.c codebook.c envelope.c floor0.c floor1.c info.c lookup.c lpc.c lsp.c mapping0.c mdct.c
    psy.c registry.c res0.c sharedbook.c smallft.c synthesis.c vorbisfile.c window.c)
list(TRANSFORM GB_VORBIS_SOURCES PREPEND "${GB_THIRDPARTY_DIR}/vorbis/lib/")
add_library(gb_vorbis STATIC ${GB_VORBIS_SOURCES})
target_include_directories(gb_vorbis SYSTEM PUBLIC "${GB_THIRDPARTY_DIR}/vorbis/include")
target_include_directories(gb_vorbis PRIVATE "${GB_THIRDPARTY_DIR}/vorbis/lib")
target_link_libraries(gb_vorbis PUBLIC gb_ogg $<$<PLATFORM_ID:Linux>:m>)
gambit_silence_warnings(gb_vorbis)
add_library(vorbis::vorbisfile ALIAS gb_vorbis)
