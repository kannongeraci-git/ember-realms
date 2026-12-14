#include "Secure.h"

#include "Crypto.h"

#include <monocypher.h>

#include <cstring>
#include <format>

namespace realms::secure {
namespace {

// Both keys, from the two exchanges and everything both sides said: client->server first, then server->client.
void Derive(const Key& ss1, const Key& ss2, const Key& clientOnce, const Key& serverPub, const Key& serverOnce, Key& c2s, Key& s2c, std::uint8_t check[16]) {
    std::uint8_t in[16 + 5 * 32];
    std::memcpy(in, "ember-realms-v1", 16);
    std::memcpy(in + 16, clientOnce.data(), 32);
    std::memcpy(in + 48, serverPub.data(), 32);
    std::memcpy(in + 80, serverOnce.data(), 32);
    std::memcpy(in + 112, ss1.data(), 32);
    std::memcpy(in + 144, ss2.data(), 32);
    std::uint8_t out[64];
    crypto_blake2b(out, 64, in, sizeof in);
    std::memcpy(c2s.data(), out, 32);
    std::memcpy(s2c.data(), out + 32, 32);
    crypto_blake2b_keyed(check, 16, s2c.data(), 32, reinterpret_cast<const std::uint8_t*>("server ok"), 9);
    crypto_wipe(in, sizeof in);
    crypto_wipe(out, sizeof out);
}

void Nonce(std::uint64_t counter, std::uint8_t nonce[24]) {
    std::memset(nonce, 0, 24);
    for (int i = 0; i < 8; ++i) nonce[i] = std::uint8_t(counter >> (8 * i));
}

} // namespace

KeyPair KeyPair::Make() {
    Key secret{};
    crypto::RandomBytes(secret.data(), secret.size());
    return FromSecret(secret);
}

KeyPair KeyPair::FromSecret(const Key& secret) {
    KeyPair k;
    k.secret = secret;
    crypto_x25519_public_key(k.pub.data(), k.secret.data());
    return k;
}

std::string Hex(const Key& k) {
    std::string s;
    for (std::uint8_t b : k) s += std::format("{:02x}", b);
    return s;
}

bool FromHex(const std::string& hex, Key& out) {
    if (hex.size() != 64) return false;
    for (std::size_t i = 0; i < 32; ++i) {
        unsigned v = 0;
        for (int k = 0; k < 2; ++k) {
            const char c = hex[2 * i + std::size_t(k)];
            v = v * 16 + unsigned(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99);
        }
        if (v > 255) return false;
        out[i] = std::uint8_t(v);
    }
    return true;
}

std::string Fingerprint(const Key& pub) {
    std::uint8_t h[8];
    crypto_blake2b(h, 8, pub.data(), pub.size());
    return std::format("{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}", h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
}

Session Session::Client(const KeyPair& clientOnce, const Key& serverPub, const Key& serverOncePub, const std::uint8_t check[16], bool& checkOk) {
    Key ss1{}, ss2{};
    crypto_x25519(ss1.data(), clientOnce.secret.data(), serverPub.data());
    crypto_x25519(ss2.data(), clientOnce.secret.data(), serverOncePub.data());
    Session s;
    std::uint8_t want[16];
    Derive(ss1, ss2, clientOnce.pub, serverPub, serverOncePub, s.send, s.recv, want);
    checkOk = crypto_verify16(want, check) == 0;
    s.ready = checkOk;
    crypto_wipe(ss1.data(), 32);
    crypto_wipe(ss2.data(), 32);
    return s;
}

Session Session::Server(const KeyPair& serverOwn, const KeyPair& serverOnce, const Key& clientOncePub, std::uint8_t check[16]) {
    Key ss1{}, ss2{};
    crypto_x25519(ss1.data(), serverOwn.secret.data(), clientOncePub.data());
    crypto_x25519(ss2.data(), serverOnce.secret.data(), clientOncePub.data());
    Session s;
    Derive(ss1, ss2, clientOncePub, serverOwn.pub, serverOnce.pub, s.recv, s.send, check);
    s.ready = true;
    crypto_wipe(ss1.data(), 32);
    crypto_wipe(ss2.data(), 32);
    return s;
}

std::vector<std::uint8_t> Session::Seal(const std::uint8_t* data, std::size_t size) {
    std::vector<std::uint8_t> out(kOverhead + size);
    const std::uint64_t counter = ++sent;
    out[0] = kSealed;
    for (int i = 0; i < 8; ++i) out[std::size_t(1 + i)] = std::uint8_t(counter >> (8 * i));
    std::uint8_t nonce[24];
    Nonce(counter, nonce);
    crypto_aead_lock(out.data() + kOverhead, out.data() + 9, send.data(), nonce, out.data(), 9, data, size); // (the marker and counter are checked too)
    return out;
}

bool Session::Open(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out) {
    if (!ready || size < kOverhead || data[0] != kSealed) return false;
    std::uint64_t counter = 0;
    for (int i = 0; i < 8; ++i) counter |= std::uint64_t(data[1 + i]) << (8 * i);
    if (counter == 0) return false;
    if (counter <= highest) { // late (unreliable packets can arrive out of order): only if it's new and not too late
        const std::uint64_t back = highest - counter;
        if (back >= 64 || (window >> back) & 1u) return false;
    }
    std::uint8_t nonce[24];
    Nonce(counter, nonce);
    out.resize(size - kOverhead);
    if (crypto_aead_unlock(out.data(), data + 9, recv.data(), nonce, data, 9, data + kOverhead, size - kOverhead) != 0) return false;
    if (counter > highest) {
        const std::uint64_t ahead = counter - highest;
        window = ahead >= 64 ? 0 : window << ahead;
        window |= 1u;
        highest = counter;
    } else {
        window |= std::uint64_t(1) << (highest - counter);
    }
    return true;
}

} // namespace realms::secure
