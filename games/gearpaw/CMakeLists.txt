# Gearpaw: a 3D side-scroller made with Ember. Everything it needs is baked into the .exe.
set(GEARPAW_SOURCES src/main.cpp)
if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/icon.rc)
    list(APPEND GEARPAW_SOURCES icon.rc) # .exe icon + version info
endif()
add_executable(Gearpaw ${GEARPAW_SOURCES})
target_link_libraries(Gearpaw PRIVATE Ember imgui)

include(${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake)
embed_assets(Gearpaw ${CMAKE_CURRENT_SOURCE_DIR}/assets assets)

if(MSVC)
    target_compile_options(Gearpaw PRIVATE /W4 /permissive- /utf-8)
    set_target_properties(Gearpaw PROPERTIES WIN32_EXECUTABLE ON) # no console window
else()
    target_compile_options(Gearpaw PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(MINGW)
    target_link_options(Gearpaw PRIVATE -mwindows) # a GUI app: no console window for players
endif()
set_target_properties(Gearpaw PROPERTIES FOLDER "games")
