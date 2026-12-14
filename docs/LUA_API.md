# Ember Lua API

Attach a script to an entity in C++:

```cpp
auto& script = entity.AddScript<LuaScript>("assets/scripts/drone.lua");
script.properties["radius"] = 6.0;   // shows up as self.radius
```

A script file defines any of these functions. All are optional.

```lua
function on_create(self) end            -- once, before the first update
function on_update(self, dt) end        -- every frame; dt in seconds
function on_fixed_update(self, dt) end  -- every physics tick (60 Hz); use for moving physics things
function on_destroy(self) end
```

`self` is a table that keeps whatever you store in it. `self.entity` is the entity the script is attached to.
Each script file runs in its own environment, so globals you define don't clash with other scripts.
If a script errors, the error is logged and that script pauses. Fix the file next to the .exe and press **F5**.

## vec3

| Code | Meaning |
| --- | --- |
| `vec3(x, y, z)`, `vec3(s)`, `vec3()` | Construct |
| `v.x`, `v.y`, `v.z` | Components (read/write) |
| `a + b`, `a - b`, `a * 2`, `2 * a`, `a * b`, `a / 2`, `-a`, `a == b` | Arithmetic |
| `v:length()`, `v:normalized()`, `a:dot(b)`, `a:cross(b)`, `a:lerp(b, t)` | Helpers |

Vectors are copied by value: `local p = e.position; p.y = 3` doesn't move `e`. Write it back with `e.position = p`.

## Entity

| Code | Meaning |
| --- | --- |
| `e.name` | Name (read-only) |
| `e:valid()` | False once destroyed |
| `e.position`, `e.scale` | Local position / scale (read/write) |
| `e.world_position` | Position after parents are applied (read-only) |
| `e.forward`, `e.right`, `e.up` | Direction vectors (read-only) |
| `e:rotate(axis, radians)` | Rotate in local space |
| `e:set_rotation(axis, radians)` | Set an absolute rotation |
| `e:look_at(vec3)` | Turn to face a point |
| `e:parent()`, `e:find_child(name)` | Hierarchy (nil if none) |
| `e:destroy()` | Remove at the end of the frame |
| `e.visible` | Show or hide its mesh |
| `e.light_intensity`, `e.light_color` | If it has a light |
| `e.velocity` | If it has a rigid body (read/write) |
| `e:play_animation(clip [, fade_seconds])` | Cross-fade to a clip (the entity's animator, or its model child's) |
| `e.animation` | Name of the clip playing (read-only) |
| `e.animation_speed` | Playback rate (read/write) |
| `e.animation_blend` | Blend-space parameter, e.g. a speed (read/write; switches to the blend space) |
| `e:emit(count)` | Release a burst of particles (needs a Particle Emitter) |
| `e.emitting` | Turn continuous emission on or off |

## Globals

| Code | Meaning |
| --- | --- |
| `world.find(name)` | First entity with that name, or nil |
| `world.entity_count()` | Number of entities |
| `input.key_down("w")`, `input.key_pressed("space")`, `input.key_released("e")` | Keyboard (SDL key names, plus "shift", "ctrl", "alt") |
| `input.mouse_down("left")`, `input.mouse_pressed("right")` | Mouse buttons |
| `physics.raycast(origin, dir, max_dist [, ignore_entity])` | `{entity, point, normal, distance}` or nil |
| `physics.impulse(entity, vec3 [, at_point])` | Push a dynamic body |
| `audio.play(clip [, volume, pitch])` | 2D sound |
| `audio.play_at(clip, vec3 [, volume, pitch])` | 3D sound |
| `time()` | Seconds since start |
| `log(...)` | Print to the console |

The standard Lua libraries `math`, `string`, `table`, `coroutine`, `utf8` and `os` are available.
