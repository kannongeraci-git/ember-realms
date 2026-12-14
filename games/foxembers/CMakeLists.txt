# Fox & Embers: a small game made with Ember (milestone 10). Everything it needs is baked into the .exe.
set(FOXEMBERS_SOURCES src/main.cpp)
if(WIN32)
    list(APPEND FOXEMBERS_SOURCES icon.rc) # .exe icon + version info
endif()
add_executable(FoxEmbers ${FOXEMBERS_SOURCES})
target_link_libraries(FoxEmbers PRIVATE Ember imgui)

include(${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake)
embed_assets(FoxEmbers ${CMAKE_CURRENT_SOURCE_DIR}/assets assets)

if(MSVC)
    target_compile_options(FoxEmbers PRIVATE /W4 /permissive- /utf-8)
    set_target_properties(FoxEmbers PROPERTIES WIN32_EXECUTABLE ON) # no console window
else()
    target_compile_options(FoxEmbers PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(MINGW)
    target_link_options(FoxEmbers PRIVATE -mwindows) # a GUI app: no console window for players
endif()
set_target_properties(FoxEmbers PROPERTIES FOLDER "games")
