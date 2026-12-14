add_library(Ember STATIC
    src/Log.cpp
    src/Window.cpp
    src/Input.cpp
    src/Application.cpp
    src/Shader.cpp
    src/Mesh.cpp
    src/Camera.cpp
    src/Renderer.cpp
    src/Animation.cpp
    src/Particles.cpp
    src/FileSystem.cpp
    src/Texture.cpp
    src/Assets.cpp
    src/Material.cpp
    src/Transform.cpp
    src/World.cpp
    src/Profiler.cpp
    src/Physics.cpp
    src/Controllers.cpp
    src/Audio.cpp
    src/Scripting.cpp
    src/SceneSerializer.cpp
    src/Model.cpp
)

target_include_directories(Ember PUBLIC include ${json_SOURCE_DIR}/single_include)
target_include_directories(Ember PRIVATE ${stb_SOURCE_DIR} ${cgltf_SOURCE_DIR} ${miniaudio_SOURCE_DIR} ${sol2_SOURCE_DIR}/include)

# Built-in engine assets (lit shader, ...) are baked into the library as engine/...
include(${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake)
embed_assets(Ember ${CMAKE_CURRENT_SOURCE_DIR}/assets engine FUNCTION RegisterEngineAssets)
target_link_libraries(Ember PUBLIC SDL2::SDL2-static glm::glm glad EnTT::EnTT Jolt lua)
target_compile_definitions(Ember PUBLIC GLM_ENABLE_EXPERIMENTAL SDL_MAIN_HANDLED)

if(MSVC)
    target_compile_options(Ember PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(Ember PRIVATE -Wall -Wextra -Wpedantic)
endif()

set_target_properties(Ember PROPERTIES FOLDER "engine")

if(EMBER_TRACY)
    target_link_libraries(Ember PUBLIC Tracy::TracyClient)
    target_compile_definitions(Ember PUBLIC EMBER_TRACY)
endif()
