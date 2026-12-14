#pragma once
// Encrypted connections (milestone 9): everything after the first two packets is sealed.
//
//   client -> server   Msg::Secure    u16 version, the client's one-time public key (32 bytes)
//   server -> client   Msg::SecureOk  the server's own public key (32), its one-time public key (32), a 16-byte check
//
// Both sides then work out the same two keys (one each way) from two X25519 exchanges - the client's one-time
// key with the server's own key (only the real server can do this one) and with its one-time key (so a
// key stolen later can't open old traffic) - hashed with BLAKE2b. Every packet after that is
//   0xEC, an 8-byte counter, a 16-byte tag, then the message sealed with XChaCha20-Poly1305
// (Monocypher). A packet that's been changed, replayed, or sealed with another key fails its tag and is dropped.
//
// The server's own key lives in realms_server.key next to it. The game remembers each server's key the first
// time it connects (in its settings): a server that later shows a different key is refused, because something
// may be pretending to be it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace realms::secure {

using Key = std::array<std::uint8_t, 32>;

constexpr std::uint8_t kSealed = 0xEC; // first byte of every sealed packet
constexpr std::size_t kOverhead = 1 + 8 + 16;

struct KeyPair {
    Key secret{}, pub{};
    static KeyPair Make();                      // a fresh one, from the OS's random source
    static KeyPair FromSecret(const Key& secret);
};

std::string Hex(const Key& k);
bool FromHex(const std::string& hex, Key& out);
std::string Fingerprint(const Key& pub); // a short, readable form of a public key: "3f2a-9c1e-5b7d-4e8a"

// The keys for one connection, one each way.
struct Session {
    Key send{}, recv{};
    std::uint64_t sent = 0;           // counter of the last packet sealed
    std::uint64_t highest = 0;        // highest counter opened
    std::uint64_t window = 0;         // which of the 64 counters below `highest` have been seen (replays)
    bool ready = false;

    // client side: its one-time keys, then (with the server's answer) the session
    static Session Client(const KeyPair& clientOnce, const Key& serverPub, const Key& serverOncePub, const std::uint8_t check[16], bool& checkOk);
    // server side: from the client's one-time public key; fills `check` for the answer
    static Session Server(const KeyPair& serverOwn, const KeyPair& serverOnce, const Key& clientOncePub, std::uint8_t check[16]);

    std::vector<std::uint8_t> Seal(const std::uint8_t* data, std::size_t size);
    // false: not sealed with this session's key, changed, or a replay
    bool Open(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out);
};

} // namespace realms::secure
