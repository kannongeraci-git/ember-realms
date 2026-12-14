// Ember Realms client: building characters (heroes and skeletons) into any world.
// The open world and the battle screen are separate Worlds; both use these.
#pragma once

#include "../shared/Shared.h"

#include <ember/Ember.h>

#include <glm/gtc/quaternion.hpp>

namespace realms::client {

inline glm::quat Yaw(float radians) { return glm::angleAxis(radians, glm::vec3(0, 1, 0)); }

// The player's settings that reach every scene (the world, the battle screen, the rooms indoors): set by the game's
// Settings tab, read when a scene is built and as it plays.
inline bool g_shadows = true;      // sun shadows
inline float g_musicVolume = 1.0f; // the town music and the battle music (0 to 1)
inline float g_night = 0.0f;       // 0 by day .. 1 at night, on the surface (battles fought then are darker)

// Marks weapon parts a class doesn't use (KayKit characters carry their whole kit).
struct HiddenPart {
    int unused = 0; // EnTT gives empty types no storage
};

// A hero's height against the standard 180 cm (the whole model is scaled: body, clothes, gear and weapons).
struct HeroScale {
    float scale = 1.0f;
};
// Drives a character's walk/run blend by how fast it moves: a taller hero takes longer strides, so its legs
// cycle slower for the same speed (no sliding feet).
void SetMoveSpeed(ember::Entity model, float metresPerSecond);

// Sets the rim light on every material under `e`.
void SetRim(ember::Entity e, glm::vec3 color);

// A hero model (about 1.8 m tall, facing Ember's forward) under `parent`, with its locomotion
// blend space (Idle / Walking_A / Running_A by speed). Returns the model entity (has the Animator).
// `dressed`: the Look bits chosen when the character was made (hat, cape, what they carry).
// `looks`: the Look chosen when the character was made: hat, cape and what they carry, body, hair style and
// colour, facial hair and its colour, eye colour, skin tone. Hair and eye colours and skin tone repaint the
// class's own texture; hair styles, beards and lashes are small extra pieces on the head.
// What a hero wears that shows on the model (item ids; 0 for an empty slot).
// The bow shot ("Bow_Shoot", made with the heroes: tools/hero/build_mannequin.py's BOW_RELEASE): how long it
// takes, and when the arrow leaves the string.
constexpr float kBowShotSeconds = 1.5f, kBowRelease = 0.80f;

struct Worn {
    std::uint8_t head = 0, main = 0, off = 0, feet = 0;
    bool operator==(const Worn&) const = default;
};

ember::Entity SpawnHero(ember::World& world, CharacterClass cls, ember::Entity parent, Look looks = 0, const MaskArt* mask = nullptr,
                        Worn worn = {});

// Shows what the hero wears and hides the rest: the head gear and boots ("Gear_Head_<id>", "Gear_Feet_<id>" pieces on
// the clay heroes; boots without a piece of their own wear the first pair), the
// class's weapon only while something is in the Main Hand, and a shield only while something is in the Off Hand.
void ApplyGear(ember::Entity model, CharacterClass cls, Look looks, Worn worn);

// Shows the hero's mask (painted with `art`) or hides it. (The clay heroes only; SpawnHero calls it.)
void ApplyMask(ember::Entity model, const MaskArt& art, bool wear);

// For the character creator: names, and the colours to show as swatches (r, g, b in 0..1; index 0 = the class's own).
const char* BodyName(int body);
const char* HairName(int style);
const char* BeardName(int style);
glm::vec3 HairSwatch(CharacterClass cls, int color);
glm::vec3 EyeSwatch(int color);
glm::vec3 SkinSwatch(CharacterClass cls, int tone, int body = 0);
// The heroes are the blank-faced clay templates (assets/heroes/Male_<Class>.glb, Female_<Class>.glb) when
// they're there: no hair, beard, eyes, hats or capes - skin colour and gear are the look.
bool HasTemplate(CharacterClass cls, int body = 0);
glm::vec3 ClaySkin(CharacterClass cls, int body); // the template's own skin colour
bool UsesTemplate(CharacterClass cls, Look looks);
bool HairHidden(CharacterClass cls); // (the Archer's hood covers it)

// What a class can choose in the character creator.
bool HasHat(CharacterClass cls);
const char* HatName(CharacterClass cls);              // "Helmet", "Hat"
int StyleCount(CharacterClass cls);                   // how many ways to carry their gear (at least 1)
const char* StyleName(CharacterClass cls, int style); // "Round shield", "Wand and spellbook"...

// A skeleton model with its weapons in hand, under `parent`; blend space by speed.
// `elite`: a champion - a third bigger, with a burning golden edge.
// `rank`: 2 = the crypt's boss - nearly twice the size, with a blood-red edge.
ember::Entity SpawnSkeleton(ember::World& world, MonsterKind kind, ember::Entity parent, int rank = 0);

// Plays a one-off animation (a cheer, a death); `hold` keeps the last frame instead of returning.
void PlayOnce(ember::Entity model, const char* clip, float fade = 0.2f);
// Back to the locomotion blend space.
void BackToLocomotion(ember::Entity model, float fade = 0.3f);

} // namespace realms::client
