cmake_minimum_required(VERSION 3.20)
project(Ember VERSION 0.1.0 LANGUAGES C CXX)
if(WIN32)
    enable_language(RC) # Windows resources (game icons)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Third-party dependencies (downloaded automatically on first configure)
# ---------------------------------------------------------------------------
include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Don't re-fetch dependencies on every configure")
set(FETCHCONTENT_QUIET OFF)

# SDL2: window, OpenGL context, input
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON  CACHE BOOL "" FORCE)
set(SDL_TEST   OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_SDL2MAIN ON CACHE BOOL "" FORCE)
FetchContent_Declare(SDL2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-2.30.9
    GIT_SHALLOW    TRUE)

# GLM: math library matching GLSL
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE)

# stb: single-header image loader (stb_image.h) used by Texture
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        4e9b368bfc071e97206ea5c6adba68dd0cbf8897) # pinned: a moving branch breaks re-configures

# cgltf: single-header glTF 2.0 parser used by Model
FetchContent_Declare(cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.14
    GIT_SHALLOW    TRUE)

# EnTT: header-only Entity Component System used by World
FetchContent_Declare(EnTT
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG        v3.13.2
    GIT_SHALLOW    TRUE)

# Jolt Physics: rigid bodies, collision queries, character controller.
# Configured for portability (SSE4.2, no AVX) and to leave our compiler flags alone.
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(USE_AVX OFF CACHE BOOL "" FORCE)
set(USE_AVX2 OFF CACHE BOOL "" FORCE)
set(USE_LZCNT OFF CACHE BOOL "" FORCE)
set(USE_TZCNT OFF CACHE BOOL "" FORCE)
set(USE_F16C OFF CACHE BOOL "" FORCE)
set(USE_FMADD OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
foreach(target UNIT_TESTS HELLO_WORLD PERFORMANCE_TEST SAMPLES VIEWER)
    set(TARGET_${target} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.2.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build)

# miniaudio: single-header audio playback, mixing, decoding (WAV/MP3/FLAC) and 3D spatialisation
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG        0.11.22
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  do-not-build) # header only; skip its own CMake project

# Lua 5.4: the scripting language (built below as a static C library)
FetchContent_Declare(lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG        v5.4.7
    GIT_SHALLOW    TRUE)

# sol2: C++ <-> Lua binding (header only)
FetchContent_Declare(sol2
    GIT_REPOSITORY https://github.com/ThePhD/sol2.git
    GIT_TAG        v3.5.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  do-not-build)

# nlohmann/json: JSON for scene files (header only)
FetchContent_Declare(json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  do-not-build)

# Dear ImGui (docking branch) + ImGuizmo: the editor's UI and its move/rotate/scale handles
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.9b-docking
    GIT_SHALLOW    TRUE)
FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        105e4fde45e4e74aae8973d98750820ef7aca7e2
    SOURCE_SUBDIR  do-not-build)

FetchContent_MakeAvailable(SDL2 glm stb cgltf EnTT JoltPhysics miniaudio lua sol2 json imgui imguizmo)
set_target_properties(Jolt PROPERTIES FOLDER "external")

file(GLOB LUA_SOURCES ${lua_SOURCE_DIR}/*.c)
list(FILTER LUA_SOURCES EXCLUDE REGEX "/(lua|luac|ltests|onelua)\\.c$")
add_library(lua STATIC ${LUA_SOURCES})
target_include_directories(lua PUBLIC ${lua_SOURCE_DIR})
set_target_properties(lua PROPERTIES FOLDER "external" LINKER_LANGUAGE C)
if(NOT MSVC)
    target_compile_options(lua PRIVATE -w) # third-party C; keep our build log clean
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(lua PRIVATE LUA_USE_POSIX) # mkstemp instead of tmpnam
endif()

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp ${imguizmo_SOURCE_DIR}/src)
target_link_libraries(imgui PUBLIC SDL2::SDL2-static)
set_target_properties(imgui PROPERTIES FOLDER "external")
if(NOT MSVC)
    target_compile_options(imgui PRIVATE -w)
endif() # stb has no CMakeLists, so it is only downloaded

# glad: OpenGL 4.1 core loader (pre-generated, lives in external/glad)
add_library(glad STATIC external/glad/src/gl.c)
target_include_directories(glad PUBLIC external/glad/include)
set_target_properties(glad PROPERTIES FOLDER "external")

# ---------------------------------------------------------------------------
# Engine + sandbox
# ---------------------------------------------------------------------------
# Optional: Tracy frame profiler (https://github.com/wolfpld/tracy). Build with -DEMBER_TRACY=ON, run the
# game, then connect the Tracy profiler app to see every frame's scopes live.
option(EMBER_TRACY "Build with the Tracy profiler client" OFF)
if(EMBER_TRACY)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG        v0.11.1
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(tracy)
endif()

add_subdirectory(engine)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/editor/CMakeLists.txt)
    add_subdirectory(editor)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/sandbox/CMakeLists.txt)
    add_subdirectory(sandbox)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/games/foxembers/CMakeLists.txt)
    add_subdirectory(games/foxembers)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/games/realms/CMakeLists.txt)
    add_subdirectory(games/realms)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/games/gearpaw/CMakeLists.txt)
    add_subdirectory(games/gearpaw) # Gearpaw: 3D side-scroller
endif()

if(MSVC)
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT Sandbox)
endif()
