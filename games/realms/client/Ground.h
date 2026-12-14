// Ember Realms client: seamless ground.
// The KayKit hex tiles have bevelled edges, which draw a honeycomb over the land. This builds one
// mesh that lies a few millimetres over the tiles' tops and hides those edges: a whole hexagon on
// plain ground, or just the rim on tiles that have a road or a river running across their edges.
#pragma once

#include <ember/Ember.h>

#include "../shared/Shared.h"

#include <memory>
#include <vector>

namespace realms::client {

struct HexPatch {
    glm::vec2 centre{0.0f};
    bool whole = true;          // cover the whole hexagon (plain ground)...
    std::uint8_t roadEdges = 0; // ...or only its rim, leaving a gap in the middle of these edges for a road (bit e = edge e;
    std::uint8_t riverEdges = 0; //    0 = east, clockwise seen from above), and a wider one on these for the river
};

// Adds the cover to `world`, drawn with the grass of the hex tiles (`tilePath`: the tile whose palette it uses; the
// Sunscar's sand tile makes it sand). Returns the entity (invalid if there was nothing to cover).
ember::Entity AddSeamlessGround(ember::World& world, const std::vector<HexPatch>& patches, const char* tilePath = "assets/hex/hex_grass.gltf");

// A round lake in place of a cluster of water hexes: grass up to a circular shore, a bank, and one
// sheet of water. `hexes` are the centres of the lake's hexes (they must form one blob around their middle).
ember::Entity AddRoundLake(ember::World& world, const std::vector<glm::vec2>& hexes, const char* tilePath = "assets/hex/hex_grass.gltf");

// The valley's rim: snow over every ice hex, and a wall of ice shards (tall along the edge of the open
// ground, lower and sparser beyond it). Returns the entity holding the pieces.
ember::Entity AddFrostwall(ember::World& world, const realms::Zone& zone);

} // namespace realms::client
