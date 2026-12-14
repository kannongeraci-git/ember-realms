#pragma once
// Passwords for Ember Realms accounts, without the password ever crossing the network.
//
//   key   = PBKDF2-HMAC-SHA256(password, salt + account name in lower case, kKeyRounds)   (32 bytes)
//   proof = HMAC-SHA256(key, nonce)                                                      (32 bytes)
//
// Making an account, the client sends the key (worked out from the salt the server picked); the server
// keeps the salt and the key, never the password. Logging in, the server sends the salt and a fresh nonce,
// and the client answers with the proof, which is only good for that one nonce. (The traffic itself is
// not encrypted: someone listening while an account is MADE could learn its key. Encrypting the link
// comes with hosting, milestone 9.)

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace realms::crypto {

using Digest = std::array<std::uint8_t, 32>;
using Salt = std::array<std::uint8_t, 16>;

constexpr int kKeyRounds = 20000;

Digest Sha256(const void* data, std::size_t size);
Digest HmacSha256(const void* key, std::size_t keySize, const void* data, std::size_t size);
Digest Pbkdf2Sha256(std::string_view password, const void* salt, std::size_t saltSize, int rounds);

// The account's key, from its password, salt and name (see above).
Digest AccountKey(std::string_view password, const Salt& salt, std::string_view account);
// The answer to a login challenge.
Digest Proof(const Digest& key, const Salt& nonce);
// Comparing secrets in a time that doesn't depend on where they differ.
bool SameDigest(const Digest& a, const Digest& b);
// Bytes from the operating system's random source.
void RandomBytes(void* out, std::size_t size);

} // namespace realms::crypto
