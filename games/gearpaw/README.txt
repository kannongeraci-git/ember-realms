GEARPAW - first playable (Ember engine)
=======================================

Run Gearpaw.exe. Everything (models, fonts) is built into the exe.

Gearpaw, the tinkering monkey with a mechanical arm, sets out from Mossy Hollow
across the broken causeway to the Old Workshop.

Controls
  A / D or arrow keys   move
  Space / W / Up        jump
  J or left click       punch; tap up to 3 times for a combo:
                          Gear Jab -> Piston Swing -> Boiler Breaker (finisher, double damage)
                        punch in mid-air: air jab (hits Spark Drones)
                        hold S/Down + punch in mid-air: Ground Pound (hits everything around you)
  K or right click      Gear Shield, hold (defensive arm: blocks from the front, reflects drone bolts)
  E                     talk to villagers
  Ledges                jump at a ledge edge and Gearpaw catches it with his mechanical arm;
                        Space / W / toward the wall: climb up    S / Down / away: let go
  Esc                   pause      F11  full screen

The level
  Mossy Hollow  Croak Elder (apothecary, restores your hearts), the Gator Smith
                (armsmith, explains the arm), the Elemental Elf (lore)
  Causeway      gaps, stepping pillars, a moving platform, Rust Crawlers
  The Yard      the Rust Brute: let it charge into your shield, then punch it
                while it's dazed. Reach the workshop door to finish.
  Lamps are checkpoints: pass one to light it; falls send you back there.
  Also along the way: Spark Drones (shoot bolts: reflect them with the shield, or jump and punch),
  steam vents (puff, then blast: wait for them), crates (punch them for gears), bananas (+1 heart).

Real art:     Gearpaw, a kid (1.0 m, ~37% shorter than the villagers), rigged and animated with the
              clips from his latest Meshy export only: Walking (walk; frame 0 = idle stance), Running,
              Jump_Over_Obstacle_2 (jump), Punch_Pose (Gear Jab), Right_Hand_Sword_Slash (Piston Swing),
              Charged_Slash (Boiler Breaker), Jumping_Punch (Ground Pound), Punch_Combo_4 (guard pose),
              Hang_Right_Arm (ledge hang; authored in code by tools/author_hang.py, not Meshy).
              Croak Elder, Gator Smith, Elemental Elf (static Meshy models).
Sound:        all effects synthesized by tools/gen_gearpaw_audio.py (no music, by choice).
Placeholders: ground, houses, trees, enemies, crates, drones, vents, bananas, gears, the shield disc, no hurt animation,
              villagers are static (idle sway only).

For developers (source in games/gearpaw, built with the rest of Ember):
  Gearpaw --playtest --fixed-step --no-render   a bot plays the level start to finish
  Gearpaw --at 100                              start at x = 100
  Gearpaw --talk 1                              open a conversation (0, 1, 2)
  Gearpaw --clip Monkey_Run_2                   preview one of Gearpaw's clips up close
  Change which clips play: kClipWalk / kClipRun / kCombo / kSlam at the top of src/main.cpp
  Rigged Meshy GLB in:  python3 tools/glb_shrink.py big.glb games/gearpaw/assets/models/Gearpaw.glb
  (keeps skeleton + animations, shrinks the 8K textures; ~100 MB -> ~5 MB)
  New Meshy export lost older clips? Merge them back (bones matched by name, either skeleton template):
    python3 tools/glb_merge_anims.py new.glb old.glb out.glb --only Monkey_Run,Monster_Walk
  New Meshy export? Re-add the hang clip:  python3 tools/author_hang.py new.glb games/gearpaw/assets/models/Gearpaw.glb
    (prints the grip point: copy it into kHangGripModel in src/main.cpp)
  Add a new static Meshy model:  python3 tools/meshy2glb.py model.fbx color.png normal.png out.glb
  (needs assimp; scales to 1 m tall, feet at 0, textures embedded at 1024 px)

Settings and the log: %APPDATA%\Ember\Gearpaw
