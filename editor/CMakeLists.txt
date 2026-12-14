add_library(EmberEditor STATIC
    src/Editor.cpp
)
target_include_directories(EmberEditor PUBLIC include)
target_link_libraries(EmberEditor PUBLIC Ember imgui PRIVATE glad)
if(MSVC)
    target_compile_options(EmberEditor PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(EmberEditor PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(EmberEditor PROPERTIES FOLDER "engine")
