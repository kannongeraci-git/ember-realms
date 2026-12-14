# Ember Realms: an online open-world game with tactics battles.
#   RealmsServer - the authoritative zone server (console, no graphics; Windows or Linux)
#   RealmsBots   - load-test bots that join and wander
#   Realms       - the game client

include(FetchContent)
FetchContent_Declare(enet
    GIT_REPOSITORY https://github.com/lsalzman/enet.git
    GIT_TAG        v1.3.18
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(enet)

# Code shared by all three: protocol, movement, zone layout
# Monocypher (CC0 / BSD-2; external/monocypher): X25519, XChaCha20-Poly1305 and BLAKE2b for encrypted connections
add_library(realms_monocypher STATIC ${PROJECT_SOURCE_DIR}/external/monocypher/monocypher.c)
target_include_directories(realms_monocypher PUBLIC ${PROJECT_SOURCE_DIR}/external/monocypher)
set_target_properties(realms_monocypher PROPERTIES FOLDER "external")

add_library(RealmsShared STATIC shared/Shared.cpp shared/Battle.cpp shared/Crypto.cpp shared/Secure.cpp)
target_include_directories(RealmsShared PUBLIC shared ${enet_SOURCE_DIR}/include)
target_link_libraries(RealmsShared PUBLIC glm::glm enet realms_monocypher)
if(WIN32)
    target_link_libraries(RealmsShared PUBLIC ws2_32 winmm)
endif()
target_compile_features(RealmsShared PUBLIC cxx_std_20)

# SQLite (public domain; the amalgamation lives in external/sqlite3): the server's accounts and heroes
add_library(realms_sqlite3 STATIC ${PROJECT_SOURCE_DIR}/external/sqlite3/sqlite3.c)
target_include_directories(realms_sqlite3 PUBLIC ${PROJECT_SOURCE_DIR}/external/sqlite3)
target_compile_definitions(realms_sqlite3 PRIVATE SQLITE_THREADSAFE=0 SQLITE_OMIT_LOAD_EXTENSION SQLITE_DEFAULT_FOREIGN_KEYS=1)
set_target_properties(realms_sqlite3 PROPERTIES FOLDER "external")

add_executable(RealmsServer server/main.cpp server/Store.cpp)
target_link_libraries(RealmsServer PRIVATE RealmsShared realms_sqlite3)
if(UNIX AND NOT APPLE)
    target_link_options(RealmsServer PRIVATE -static-libstdc++ -static-libgcc) # (runs on any Linux with glibc 2.38+: Ubuntu 24.04, Debian 13)
endif()

add_executable(RealmsBots bots/main.cpp)
target_link_libraries(RealmsBots PRIVATE RealmsShared)

set(REALMS_CLIENT_SOURCES client/main.cpp client/Characters.cpp client/Arena.cpp client/Ground.cpp client/Interior.cpp client/Doll.cpp)
if(WIN32)
    list(APPEND REALMS_CLIENT_SOURCES client/icon.rc)
endif()
add_executable(Realms ${REALMS_CLIENT_SOURCES})
target_link_libraries(Realms PRIVATE Ember imgui RealmsShared)
include(${PROJECT_SOURCE_DIR}/cmake/EmbedFiles.cmake)
embed_assets(Realms ${CMAKE_CURRENT_SOURCE_DIR}/assets assets)
if(MINGW)
    target_link_options(Realms PRIVATE -mwindows)
endif()

foreach(t RealmsShared RealmsServer RealmsBots Realms)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    set_target_properties(${t} PROPERTIES FOLDER "games/realms")
endforeach()
