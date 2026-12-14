# Ember: a 3D game engine written from scratch in C++

**Status: work in progress.** Ember is a personal project. I use it to learn how a game engine is built from first principles. The engine core is well along; the games built on it are prototypes and none of them is finished.

C++20 · OpenGL 4.1 · SDL2 · EnTT · Jolt Physics · Lua 5.4 · Dear ImGui · ENet · CMake

![Fox & Embers, the first game built on Ember](docs/milestone10_title.png)

## What it is

Ember is a 3D engine with an editor, written over ten milestones. Each milestone added one system and ended with an automated test that proves it works. Three game prototypes run on it, and a fourth game is being designed for it:

- **Ember Realms:** an online multiplayer prototype with an authoritative server, client-side prediction and turn-based tactics battles. It is the main work in progress.
- **Gearpaw:** a 3D side-scroller (first playable level). A monkey with a mechanical arm punches, combos, blocks with a shield and climbs ledges.
- **Fox & Embers:** a small single-player prototype (collect embers, light the shrine).
- **Sealed Oath:** a story-driven JRPG in its own repository (see below).

Each game is tested by a bot: Fox & Embers and Gearpaw have bots that play the level start to finish, Ember Realms has an autopilot that finds and plays battles, and Sealed Oath has a bot that fights the final boss.

## Highlights

| Area | What I built |
| --- | --- |
| Rendering | Physically based shading (Cook-Torrance), shadow maps, HDR with ACES tone mapping, a procedural sky, GPU instancing, frustum culling |
| Architecture | An entity-component system (EnTT), a scene graph, an asset cache with generational handles, an embedded virtual file system, shader hot reload |
| Physics | Jolt Physics with rigid bodies, raycasts and a capsule character controller (slopes, stairs, moving platforms) |
| Animation and effects | Skeletal animation with GPU skinning, cross-fades and blend spaces; a CPU particle system with presets |
| Scripting and data | Lua 5.4 through sol2 with hot reload; JSON scene save and load |
| Tools | A Dear ImGui editor: hierarchy, inspector, move/rotate/scale gizmos, drag and drop, undo/redo, play/stop that restores the scene |
| Networking (Realms) | A 30 Hz authoritative server over UDP (ENet), client prediction with reconciliation, interest management, load-tested with 49 bots (about 1 ms per server tick) |
| Testing | Command-line done-tests for every milestone (save/load round trips, an editor test, an animation test, a bot that plays each game) |

![Ember Realms: the online world](docs/realms_m4_world.png)

![Ember Realms: a tactics battle](docs/realms_m3_arenas.png)

![The editor](docs/milestone9_editor.png)

## The games

### Ember Realms

An online open world with a high three-quarter camera. Touching a group of monsters opens a battle "bubble" in the shared world that other players can walk into and join, and the fight moves to a turn-based tactics screen. The server decides every outcome; clients predict their own movement. Done so far: the online walkaround, a valley generated from a seed (town, river, forest, ruins, farms, lake), monster camps, tactics battles with turn order by speed, height and facing bonuses, line of fire, levels, stat points, loot and gear. Next: accounts, more areas and enemies, and battle balance.

### Gearpaw

![Gearpaw in Mossy Hollow, with the Croak Elder](docs/gearpaw.png)

A 3D side-scroller, first playable level: from Mossy Hollow across a broken causeway to the Old Workshop. Gearpaw punches in a three-hit combo, ground-pounds, blocks and reflects bolts with a shield arm, and catches ledges with his mechanical arm. Three villagers to talk to, Rust Crawlers, Spark Drones, a Rust Brute mini-boss, steam vents and checkpoints. The main character is a rigged and animated model, and Python tools in `tools/` shrink exports, merge animation clips and author a ledge-hang clip. Many level pieces are still placeholders. Code: `games/gearpaw`.

### Fox & Embers

The first game made on the engine, used to prove the whole pipeline end to end: a level, HUD, menus, settings, music, a packaged Windows build and a bot that finishes it. Code: `games/foxembers`.

### Sealed Oath (separate repository)

![Sealed Oath style target](docs/sealed_oath_style_frame.png)

A story-driven JRPG with my own story and characters. In battle you read the enemy's attack pattern and enter directional inputs to guard and to build "Arts" (combo moves). It lives in its own repository, [sealed-oath](https://github.com/kannongeraci-git/sealed-oath), and is designed to use Ember as a library without changing the engine's source. So far: the combat rules in plain C++, all game content in Lua data files, 163 automated checks (including a bot that shows a player who reads the boss's patterns wins and one who guesses loses), and early playable battle prototypes built on SDL2 while the Ember-based battle screen is in progress. The image above is the target look, not an in-game capture.

## Try it

The quickest way is the Windows build on the [Releases](../../releases) page: unzip it and run the `.exe`. To build from source:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   # the first run downloads the libraries
cmake --build build -j
./build/sandbox/Sandbox                          # the engine sandbox and editor
```

On Windows, Visual Studio 2022 with "Desktop development with C++" can open the folder directly. To run Ember Realms locally:

```bash
./build/games/realms/RealmsServer                # terminal 1
./build/games/realms/Realms                      # terminal 2: enter the realm at 127.0.0.1
./build/games/realms/RealmsBots --count 49       # optional: load test with bots
./build/games/gearpaw/Gearpaw                    # Gearpaw
```

## Repository layout

```
engine/        the engine (a static library)
editor/        the Dear ImGui editor
sandbox/       a test app with sample scenes
games/         Ember Realms, Gearpaw and Fox & Embers (prototypes)
tools/         asset, audio and packaging scripts (Python)
docs/          screenshots, the Lua API and the full milestone notes
```

The full milestone-by-milestone notes, controls and API examples are in [docs/ENGINE_DETAILS.md](docs/ENGINE_DETAILS.md).

## What's next

- Ember Realms: accounts, more areas and enemies, more balanced battles
- Engine: gamepad support, sorted transparency for water and glass, GPU timing in the profiler
- A second rendering back end (Vulkan or Direct3D 12) behind the same renderer interface

## Credits

Ember's own code is mine. Third-party libraries are downloaded at build time under their own licences (MIT, zlib or similar). Third-party art, fonts and their licences are listed in [docs/ASSET_CREDITS.md](docs/ASSET_CREDITS.md). Among them are KayKit by Kay Lousberg (CC0), Khronos glTF sample models (CC BY 4.0 and others) and fonts under Apache 2.0 and the SIL Open Font License. Some models were created with Meshy (CC BY 4.0).
