// Ember Realms client: the battle screen.
//
// When you enter a battle the screen swirls into this: a separate World holding only the fight.
// It has the tactics battleground of square tiles (the same BattleField the server uses),
// dressed for wherever the fight began (forest, ruins, shore, highland, town, farm or meadow),
// with its own sky, light, camera and music. The fighters stand on its tiles and act out what the
// server says happened: walks, blows, potions, deaths.
#pragma once

#include "../shared/Battle.h"
#include "Characters.h"

#include <ember/Ember.h>

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace realms::client {

enum class ArenaTheme { Meadow, Forest, Ruins, Shore, Highland, Town, Farm };
// The look of the land around a bubble: its region, or water / forest close by.
ArenaTheme ThemeFor(const Zone& zone, glm::vec2 centre);
const char* ThemeName(ArenaTheme theme);

class BattleArena {
public:
    BattleArena(const Zone& zone, const BattleField& field, std::uint32_t seed);

    // --- the fighters: set from the battle's state, then moved by what the server says happened ---
    void Sync(const std::vector<BattleUnit>& units, const std::function<std::string(std::uint16_t)>& heroName);
    std::function<Look(std::uint16_t)> heroLook; // how each hero is dressed (set before Sync; optional)
    std::function<const MaskArt*(std::uint16_t)> heroMask; // and their masks (optional)
    std::function<Worn(std::uint16_t)> heroWorn;           // and what they wear (optional)
    void OnMoved(UnitKey unit, const std::vector<std::uint8_t>& path, int facing);
    // natural, total: the attack roll (the d20, and with its bonus); a miss shows as a dodge.
    void OnHit(UnitKey attacker, UnitKey target, int damage, int hpLeft, std::uint8_t flags, int facing, int natural = 0, int total = 0);
    void OnHeal(UnitKey unit, int amount, int hp);
    void OnFace(UnitKey unit, int facing);
    void SetTurn(UnitKey unit) { m_turn = unit, m_hasTurn = true; }
    void Cheer(std::uint8_t side); // the winners celebrate
    bool Busy() const;             // an action is still playing

    // --- tile marks (set every frame) and picking ---
    enum class Mark { Move = 0, Attack = 1, Path = 2, Turn = 3, Exit = 4 };
    void ClearMarks();
    void MarkTile(int tile, Mark mark);
    int PickTile(glm::vec2 mouse, glm::vec2 screenSize); // the tile under the cursor (-1: none)
    glm::vec2 ScreenOf(int tile, glm::vec2 screenSize, float height = 0.0f); // where a tile's middle (or a point above it) is drawn

    // `input`: Q/E turn the view a quarter, the mouse wheel zooms.
    void Update(float dt, bool input);
    void Render(float aspectRatio);
    bool CameraMatrices(float aspectRatio, glm::mat4& view, glm::mat4& projection, glm::vec3& eye);
    void SetMusicVolume(float volume) { m_musicTarget = volume; }
    // Turns the view (to a diagonal, FFT-style) so the camera looks from `side` (a world direction).
    void ViewFrom(glm::vec2 side);

    struct Label {
        glm::vec3 pos; // above the head
        std::string text;
        bool monster, alive, active;
        float hp;      // shown health, 0..1 (drains smoothly)
        int hpNow, hpMax;
    };
    std::vector<Label> Labels() const;
    struct Floater { // a number rising off a unit
        glm::vec3 pos;
        std::string text;
        glm::vec3 color;
        float age = 0.0f;
        bool big = false;
    };
    const std::vector<Floater>& Floaters() const { return m_floaters; }
    ArenaTheme Theme() const { return m_theme; }

private:
    struct Unit {
        UnitKey key;
        std::uint8_t kind = 0;
        ember::Entity root, model;
        std::string label;
        int tile = 0;
        std::vector<int> path; // tiles still to walk
        float walk = 0.0f;     // progress to path.front()
        float yaw = 0.0f, shownYaw = 0.0f;
        int hp = 1, maxHp = 1;
        float shownHp = 1.0f;
        bool alive = true;
        float oneShot = 0.0f; // seconds left of a one-off animation
        bool bow = false;     // a hero with a bow in hand: draws and looses it to attack
    };
    struct Impact { // a blow (or a potion) lands a moment after its animation starts
        float delay;
        UnitKey target;
        int amount, hp;
        std::uint8_t flags;
        bool heal;
        int natural = 0, total = 0;
    };
    struct Bolt {
        ember::Entity e;
        glm::vec3 from, to;
        float t = 0.0f, delay = 0.0f;
    };
    struct TileView {
        ember::Entity e;
        float top = 0.0f, delay = 0.0f;
    };
    Unit* Find(UnitKey key);
    glm::vec3 TilePos(int tile) const; // the middle of its top, as risen so far
    float Rise(float delay) const;
    void Play(Unit& u, const char* clip, float seconds);
    void Land(const Impact& impact);
    void BuildBackdrop(const Zone& zone, std::uint32_t seed);
    void BuildTiles(const Zone& zone, std::uint32_t seed);
    ember::Entity Prop(const char* asset, glm::vec3 pos, float yaw, float scale);

    ember::World m_world;
    std::shared_ptr<ember::Mesh> m_cube, m_frame;
    BattleField m_field;
    ArenaTheme m_theme;
    Realm m_realm = Realm::Valley; // where the battle is (the boss's name)
    std::vector<TileView> m_tiles;
    std::array<ember::Entity, BattleField::kSize * BattleField::kSize> m_overlay; // one mark per floor tile
    std::array<std::int8_t, BattleField::kSize * BattleField::kSize> m_markOf{};  // -1: none
    std::vector<int> m_marked;
    ember::MaterialRef m_markMat[5];
    std::vector<Unit> m_units;
    std::vector<Impact> m_impacts;
    std::vector<Bolt> m_bolts;
    std::vector<Floater> m_floaters;
    UnitKey m_turn;
    bool m_hasTurn = false;
    ember::Entity m_camera, m_music;
    float m_age = 0.0f, m_acting = 0.0f;
    glm::vec3 m_focus{0.0f, 0.8f, 0.0f};
    float m_yaw = 0.785f, m_yawShown = 0.785f, m_zoom = 30.0f, m_zoomShown = 70.0f;
    float m_musicTarget = 0.45f;
};

} // namespace realms::client
