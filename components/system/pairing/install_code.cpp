/*
 * =============================================================================
 * FILE:        install_code.cpp
 * PROJECT:     Smartyy Home
 * VERSION:     1.0.0
 * =============================================================================
 *
 * SHA-256 (FIPS 180-4) and HMAC-SHA256 (RFC 2104), plus the pairing proof
 * built on them. See install_code.h for why this is written out rather than
 * calling mbedTLS, and tests/host/test_install_code.cpp for the published
 * vectors that check it.
 * =============================================================================
 */

#include "install_code.h"

#include <cstring>

namespace {

/* First 32 bits of the fractional parts of the cube roots of the first 64
 * primes. FIPS 180-4, section 4.2.2. */
const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
};

inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

inline uint32_t ch(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (~x & z);
}

inline uint32_t maj(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (x & z) ^ (y & z);
}

inline uint32_t bigSigma0(uint32_t x) {
    return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22);
}

inline uint32_t bigSigma1(uint32_t x) {
    return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25);
}

inline uint32_t smallSigma0(uint32_t x) {
    return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
}

inline uint32_t smallSigma1(uint32_t x) {
    return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10);
}

/** Compress one 64-byte block into the running state. */
void transform(uint32_t state[8], const uint8_t block[SHA256_BLOCK_LEN]) {
    uint32_t w[64];

    /* Big-endian, explicitly: the ESP32 is little-endian and a memcpy here
     * would produce a different digest on each architecture. */
    for (int i = 0; i < 16; i++) {
        w[i] = (static_cast<uint32_t>(block[i * 4 + 0]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               (static_cast<uint32_t>(block[i * 4 + 3]));
    }
    for (int i = 16; i < 64; i++) {
        w[i] = smallSigma1(w[i - 2]) + w[i - 7] + smallSigma0(w[i - 15]) + w[i - 16];
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + bigSigma1(e) + ch(e, f, g) + K[i] + w[i];
        const uint32_t t2 = bigSigma0(a) + maj(a, b, c);
        h                 = g;
        g                 = f;
        f                 = e;
        e                 = d + t1;
        d                 = c;
        c                 = b;
        b                 = a;
        a                 = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

}  // namespace

/* ─── SHA-256 ────────────────────────────────────────────────────────────── */

void sha256Init(Sha256Ctx& ctx) {
    /* First 32 bits of the fractional parts of the square roots of the first
     * eight primes. FIPS 180-4, section 5.3.3. */
    ctx.state[0]  = 0x6a09e667;
    ctx.state[1]  = 0xbb67ae85;
    ctx.state[2]  = 0x3c6ef372;
    ctx.state[3]  = 0xa54ff53a;
    ctx.state[4]  = 0x510e527f;
    ctx.state[5]  = 0x9b05688c;
    ctx.state[6]  = 0x1f83d9ab;
    ctx.state[7]  = 0x5be0cd19;
    ctx.bit_count = 0;
    ctx.buffered  = 0;
    std::memset(ctx.buffer, 0, sizeof(ctx.buffer));
}

void sha256Update(Sha256Ctx& ctx, const uint8_t* data, size_t len) {
    if (data == nullptr) {
        return;
    }
    ctx.bit_count += static_cast<uint64_t>(len) * 8;

    while (len > 0) {
        const size_t room = SHA256_BLOCK_LEN - ctx.buffered;
        const size_t take = (len < room) ? len : room;
        std::memcpy(ctx.buffer + ctx.buffered, data, take);
        ctx.buffered += take;
        data += take;
        len -= take;

        if (ctx.buffered == SHA256_BLOCK_LEN) {
            transform(ctx.state, ctx.buffer);
            ctx.buffered = 0;
        }
    }
}

void sha256Final(Sha256Ctx& ctx, uint8_t out[SHA256_DIGEST_LEN]) {
    const uint64_t total_bits = ctx.bit_count;

    /* Padding: a single 1 bit, then zeroes, then the length as 64 bits big
     * endian, arranged so the whole message is a multiple of 64 bytes. */
    const uint8_t one = 0x80;
    sha256Update(ctx, &one, 1);
    ctx.bit_count = total_bits; /* padding is not part of the length */

    const uint8_t zero = 0x00;
    while (ctx.buffered != 56) {
        sha256Update(ctx, &zero, 1);
        ctx.bit_count = total_bits;
    }

    uint8_t len_be[8];
    for (int i = 0; i < 8; i++) {
        len_be[i] = static_cast<uint8_t>((total_bits >> (56 - 8 * i)) & 0xFF);
    }
    sha256Update(ctx, len_be, 8);

    for (int i = 0; i < 8; i++) {
        out[i * 4 + 0] = static_cast<uint8_t>((ctx.state[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<uint8_t>((ctx.state[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<uint8_t>((ctx.state[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<uint8_t>((ctx.state[i]) & 0xFF);
    }
}

void sha256(const uint8_t* data, size_t len, uint8_t out[SHA256_DIGEST_LEN]) {
    Sha256Ctx ctx;
    sha256Init(ctx);
    sha256Update(ctx, data, len);
    sha256Final(ctx, out);
}

/* ─── HMAC-SHA256 ────────────────────────────────────────────────────────── */

void hmacSha256(const uint8_t* key, size_t key_len, const uint8_t* data, size_t data_len,
                uint8_t out[SHA256_DIGEST_LEN]) {
    uint8_t k[SHA256_BLOCK_LEN];
    std::memset(k, 0, sizeof(k));

    /* RFC 2104: a key longer than the block is replaced by its own hash;
     * anything shorter is zero-padded. */
    if (key_len > SHA256_BLOCK_LEN) {
        sha256(key, key_len, k);
    } else if (key != nullptr && key_len > 0) {
        std::memcpy(k, key, key_len);
    }

    uint8_t ipad[SHA256_BLOCK_LEN];
    uint8_t opad[SHA256_BLOCK_LEN];
    for (size_t i = 0; i < SHA256_BLOCK_LEN; i++) {
        ipad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
        opad[i] = static_cast<uint8_t>(k[i] ^ 0x5c);
    }

    uint8_t inner[SHA256_DIGEST_LEN];
    Sha256Ctx ctx;
    sha256Init(ctx);
    sha256Update(ctx, ipad, SHA256_BLOCK_LEN);
    sha256Update(ctx, data, data_len);
    sha256Final(ctx, inner);

    sha256Init(ctx);
    sha256Update(ctx, opad, SHA256_BLOCK_LEN);
    sha256Update(ctx, inner, SHA256_DIGEST_LEN);
    sha256Final(ctx, out);

    /* Do not leave the derived key sitting in stack memory. */
    std::memset(k, 0, sizeof(k));
    std::memset(ipad, 0, sizeof(ipad));
    std::memset(opad, 0, sizeof(opad));
}

/* ─── The pairing proof ──────────────────────────────────────────────────── */

void pairComputeProof(const char* install_code, uint32_t nonce, uint8_t device_type,
                      uint16_t fw_version, uint8_t hw_revision, uint8_t out[PAIR_PROOF_LEN]) {
    std::memset(out, 0, PAIR_PROOF_LEN);
    if (install_code == nullptr || install_code[0] == '\0') {
        return;
    }

    /*
     * The message is built explicitly byte by byte rather than by hashing the
     * struct: a packed struct is still subject to the host's endianness, and a
     * proof that differs between an ESP32 and a test machine would be a bug
     * that only ever appeared on real hardware.
     *
     * A domain-separation prefix keeps this tag from being interchangeable
     * with any other use of the same install code added later.
     */
    uint8_t msg[16];
    size_t n = 0;
    msg[n++] = 'S';
    msg[n++] = 'M';
    msg[n++] = 'T';
    msg[n++] = 'Y';
    msg[n++] = 'p'; /* "pair" */
    msg[n++] = static_cast<uint8_t>((nonce >> 24) & 0xFF);
    msg[n++] = static_cast<uint8_t>((nonce >> 16) & 0xFF);
    msg[n++] = static_cast<uint8_t>((nonce >> 8) & 0xFF);
    msg[n++] = static_cast<uint8_t>((nonce) & 0xFF);
    msg[n++] = device_type;
    msg[n++] = static_cast<uint8_t>((fw_version >> 8) & 0xFF);
    msg[n++] = static_cast<uint8_t>((fw_version) & 0xFF);
    msg[n++] = hw_revision;

    uint8_t full[SHA256_DIGEST_LEN];
    hmacSha256(reinterpret_cast<const uint8_t*>(install_code), std::strlen(install_code), msg, n,
               full);

    std::memcpy(out, full, PAIR_PROOF_LEN);
    std::memset(full, 0, sizeof(full));
}

bool pairProofMatches(const uint8_t* a, const uint8_t* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    /* Constant time in the length of the tag: accumulate every difference
     * rather than returning at the first one. */
    uint8_t diff = 0;
    for (size_t i = 0; i < PAIR_PROOF_LEN; i++) {
        diff = static_cast<uint8_t>(diff | (a[i] ^ b[i]));
    }
    return diff == 0;
}

bool installCodeIsValid(const char* code) {
    if (code == nullptr) {
        return false;
    }
    const size_t len = std::strlen(code);
    return len >= INSTALL_CODE_MIN && len <= INSTALL_CODE_MAX;
}
