/*
 * =============================================================================
 * FILE:        install_code.h
 * PROJECT:     Smartyy Home
 * VERSION:     1.0.0
 * LICENSE:     MIT
 * PLATFORM:    All ESP32 variants (ESP-IDF v5.x) + host unit tests
 * =============================================================================
 *
 * Install-code proof for pairing.
 *
 * =============================================================================
 * WHAT THIS IS FOR
 * =============================================================================
 *
 * Pairing was confirmed but not authenticated. A device announced itself, the
 * controller queued it, and a human pressed accept. The nonce in the
 * announcement identified a candidate but proved nothing about it, so anything
 * within radio range during the pairing window could be queued — and a user
 * who sees "New LIGHT found" while installing a light will press yes.
 *
 * An install code is a secret shared between a house's controller and its
 * devices: printed on the box, entered once on the controller. A device proves
 * it knows the code by putting a short authentication tag in its announcement.
 * The code itself is never transmitted.
 *
 * This does not replace the accept button. It removes the *silent* half of the
 * attack — getting queued in the first place — and leaves the human
 * confirmation in place on top of it.
 *
 * =============================================================================
 * WHAT IT DOES NOT STOP, AND WHY
 * =============================================================================
 *
 * An attacker who captures a legitimate announcement holds a valid
 * (nonce, proof) pair and can replay it verbatim. The controller de-duplicates
 * by nonce, so a replay does not create a second candidate — but if the real
 * device is then powered off or carried away, the attacker can answer the
 * PAIR_DEVICE broadcast in its place and take the UID.
 *
 * Fixing that needs freshness the controller chooses: a challenge sent to the
 * device and a response over it. There is no room for one — PAIR_DEVICE
 * already uses 8 of the 10 available parameter bytes — so it would mean
 * changing the wire format and reflashing every device. That is a deliberate
 * deferral, not an oversight. See docs/SECURITY-HARDENING.md.
 *
 * What the code does buy, concretely: an attacker must now already have been
 * in radio range while a genuine device of the same house was pairing. Before
 * it, they only had to be in range at all.
 *
 * =============================================================================
 * WHY THE TAG IS ONLY FOUR BYTES
 * =============================================================================
 *
 * It goes in AnnouncementPacket::reserved, which is four bytes wide. Using it
 * keeps every already-flashed device on the network; a wider tag would change
 * the frame length, and protoInspect() would reject every old announcement as
 * malformed.
 *
 * Thirty-two bits is short for a MAC, and would be indefensible if a forgery
 * were worth much on its own. It is not: a forged tag only gets a candidate
 * into a queue that holds a handful of entries, expires in two minutes, and
 * still requires a person to press accept. A blind forgery has a 1-in-4-billion
 * chance per attempt, and each attempt is one radio frame in front of a user
 * who is watching a list of devices appear.
 *
 * =============================================================================
 * THE CODE ITSELF
 * =============================================================================
 *
 * A string, compared byte for byte, so its strength is entirely the
 * installer's choice. There is deliberately no default: a shipped default
 * would be worse than nothing, because it would look like protection while
 * being public knowledge. A controller with no code configured logs a warning
 * and pairs as it always did.
 *
 * =============================================================================
 */

#ifndef INSTALL_CODE_H
#define INSTALL_CODE_H

#include <cstddef>
#include <cstdint>

/* ─── Sizes ──────────────────────────────────────────────────────────────── */

/** Bytes of authentication tag carried in an announcement. */
#define PAIR_PROOF_LEN 4

/** Longest install code accepted, not counting the terminator. */
#define INSTALL_CODE_MAX 32

/** Shortest install code accepted. Below this it is theatre, not a secret. */
#define INSTALL_CODE_MIN 8

/* ─── SHA-256 and HMAC ───────────────────────────────────────────────────── */
/*
 * Implemented here rather than called out to mbedTLS so that this component
 * stays free of ESP-IDF and can be run, and therefore checked, on an ordinary
 * machine. Both are verified against the published vectors — FIPS 180-4 for
 * SHA-256, RFC 4231 for HMAC — in tests/host/test_install_code.cpp. That is
 * the only reason writing them out is defensible: "did I get it right" is a
 * question with a published answer.
 */

#define SHA256_DIGEST_LEN 32
#define SHA256_BLOCK_LEN  64

struct Sha256Ctx {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t buffer[SHA256_BLOCK_LEN];
    size_t buffered;
};

void sha256Init(Sha256Ctx& ctx);
void sha256Update(Sha256Ctx& ctx, const uint8_t* data, size_t len);
void sha256Final(Sha256Ctx& ctx, uint8_t out[SHA256_DIGEST_LEN]);

/** @brief One-shot SHA-256. */
void sha256(const uint8_t* data, size_t len, uint8_t out[SHA256_DIGEST_LEN]);

/** @brief HMAC-SHA256 over @p data with @p key. */
void hmacSha256(const uint8_t* key, size_t key_len, const uint8_t* data, size_t data_len,
                uint8_t out[SHA256_DIGEST_LEN]);

/* ─── The pairing proof ──────────────────────────────────────────────────── */

/**
 * @brief Derive the tag a device puts in its announcement.
 *
 * Bound to every field of the announcement that describes *which* device this
 * is, so a captured tag cannot be reused to claim a different identity — a
 * tag heard from a light cannot be presented by something calling itself a
 * lock.
 *
 * @param install_code  NUL-terminated shared secret.
 * @param nonce         This boot's pairing nonce.
 * @param device_type   DeviceType, as sent on the wire.
 * @param fw_version    Firmware version, as sent.
 * @param hw_revision   Hardware revision, as sent.
 * @param out           Receives PAIR_PROOF_LEN bytes.
 */
void pairComputeProof(const char* install_code, uint32_t nonce, uint8_t device_type,
                      uint16_t fw_version, uint8_t hw_revision, uint8_t out[PAIR_PROOF_LEN]);

/**
 * @brief Compare two proofs without leaking where they differ.
 *
 * A byte-for-byte compare that returns early tells an attacker how much of a
 * guess was right, which turns 2^32 work into 4 x 2^8. Always compares the
 * whole tag.
 */
bool pairProofMatches(const uint8_t* a, const uint8_t* b);

/**
 * @brief Is this string usable as an install code?
 *
 * Length only. Anything cleverer would be guessing at the installer's threat
 * model, and a length floor is the one rule that is always right.
 */
bool installCodeIsValid(const char* code);

#endif /* INSTALL_CODE_H */
