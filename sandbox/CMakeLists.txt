add_executable(Sandbox src/main.cpp)
target_link_libraries(Sandbox PRIVATE Ember EmberEditor)

# Bake everything in assets/ into the executable so Sandbox.exe runs on its own.
# (Files in an assets/ folder next to the .exe still take priority, so you can edit
#  shaders and textures without rebuilding.)
include(${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake)
embed_assets(Sandbox ${CMAKE_CURRENT_SOURCE_DIR}/assets assets)

if(MSVC)
    target_compile_options(Sandbox PRIVATE /W4 /permissive- /utf-8)
    set_property(TARGET Sandbox PROPERTY VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:Sandbox>")
else()
    target_compile_options(Sandbox PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Copy assets next to the executable after every build (enables live editing + F5 shader reload)
add_custom_command(TARGET Sandbox POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/assets
            $<TARGET_FILE_DIR:Sandbox>/assets
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${PROJECT_SOURCE_DIR}/engine/assets
            $<TARGET_FILE_DIR:Sandbox>/engine
    COMMENT "Copying sandbox + engine assets")

# Large sample content (Sponza, ~50 MB) is not baked into the .exe. If it is present in
# <project>/samples it is copied next to the executable; otherwise the Sponza scene says so.
if(EXISTS ${PROJECT_SOURCE_DIR}/samples)
    add_custom_command(TARGET Sandbox POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                ${PROJECT_SOURCE_DIR}/samples
                $<TARGET_FILE_DIR:Sandbox>/samples
        COMMENT "Copying sample models")
endif()

set_target_properties(Sandbox PROPERTIES FOLDER "sandbox")
