/**
 * Host-side Unity tests for the install-code proof.
 *
 * The first half of this file is not really testing our code — it is checking
 * a SHA-256 and an HMAC-SHA256 written out by hand against the vectors their
 * standards publish. That is the entire justification for having written them
 * out instead of calling mbedTLS: "did I implement this correctly" is a
 * question with an authoritative published answer, so it can be answered here
 * rather than assumed.
 *
 * Vectors marked FIPS or RFC come from those standards. The rest — the block
 * boundaries and the exactly-block-sized key — have no published vector, so
 * they were generated with Python's hashlib and hmac, which is an independent
 * implementation and therefore still a real cross-check rather than a
 * recording of whatever this file happened to produce.
 *
 * If any of these fail, nothing downstream is worth reading.
 */
#include <cstdio>
#include <cstring>
#include <string>

#include "unity.h"

#include "install_code.h"

void setUp(void) {}
void tearDown(void) {}

/* ─── Helpers ────────────────────────────────────────────────────────────── */

static std::string hex(const uint8_t* b, size_t n) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < n; i++) {
        out += digits[(b[i] >> 4) & 0xF];
        out += digits[b[i] & 0xF];
    }
    return out;
}

static std::string sha256Hex(const std::string& s) {
    uint8_t d[SHA256_DIGEST_LEN];
    sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d);
    return hex(d, sizeof(d));
}

static std::string hmacHex(const std::string& key, const std::string& msg) {
    uint8_t d[SHA256_DIGEST_LEN];
    hmacSha256(reinterpret_cast<const uint8_t*>(key.data()), key.size(),
               reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), d);
    return hex(d, sizeof(d));
}

/* ─── SHA-256 against FIPS 180-4 ─────────────────────────────────────────── */

static void test_sha256_of_the_empty_string(void) {
    /* Zero-length input still gets a full block of padding. */
    TEST_ASSERT_EQUAL_STRING("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                             sha256Hex("").c_str());
}

static void test_sha256_of_abc(void) {
    /* FIPS 180-4, appendix B.1 — the one-block worked example. */
    TEST_ASSERT_EQUAL_STRING("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                             sha256Hex("abc").c_str());
}

static void test_sha256_of_the_two_block_example(void) {
    /* FIPS 180-4, appendix B.2 — 448 bits, so padding spills into a second
     * block. This is where an off-by-one in the padding shows up. */
    TEST_ASSERT_EQUAL_STRING(
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
            sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq").c_str());
}

static void test_sha256_of_a_million_a(void) {
    /* FIPS 180-4, appendix B.3. Fed in awkward chunk sizes on purpose: the
     * streaming buffer is the part most likely to be wrong, and a one-shot
     * call would never exercise it. */
    Sha256Ctx ctx;
    sha256Init(ctx);
    const std::string chunk(1000, 'a');
    for (int i = 0; i < 1000; i++) {
        sha256Update(ctx, reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size());
    }
    uint8_t d[SHA256_DIGEST_LEN];
    sha256Final(ctx, d);
    TEST_ASSERT_EQUAL_STRING("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
                             hex(d, sizeof(d)).c_str());
}

static void test_sha256_is_the_same_whatever_the_chunking(void) {
    /* A digest that depends on how the caller split its input is a broken
     * streaming buffer. */
    const std::string msg = "the quick brown fox jumps over the lazy dog, repeatedly and at length";
    const std::string one_shot = sha256Hex(msg);

    for (size_t chunk = 1; chunk <= 9; chunk++) {
        Sha256Ctx ctx;
        sha256Init(ctx);
        for (size_t i = 0; i < msg.size(); i += chunk) {
            const size_t take = (i + chunk <= msg.size()) ? chunk : msg.size() - i;
            sha256Update(ctx, reinterpret_cast<const uint8_t*>(msg.data() + i), take);
        }
        uint8_t d[SHA256_DIGEST_LEN];
        sha256Final(ctx, d);
        TEST_ASSERT_EQUAL_STRING(one_shot.c_str(), hex(d, sizeof(d)).c_str());
    }
}

static void test_sha256_at_the_block_boundaries(void) {
    /* 55, 56, 63, 64 and 65 bytes: the sizes at which the length field either
     * fits in the final block or forces another one. Cross-checked against
     * Python's hashlib. */
    struct {
        size_t len;
        const char* want;
    } cases[] = {
            {55, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
            {56, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
            {63, "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
            {64, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
            {65, "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
    };
    for (auto& c : cases) {
        const std::string msg(c.len, 'a');
        TEST_ASSERT_EQUAL_STRING(c.want, sha256Hex(msg).c_str());
    }
}

/* ─── HMAC-SHA256 against RFC 4231 ───────────────────────────────────────── */

static void test_hmac_rfc4231_case_1(void) {
    const std::string key(20, '\x0b');
    TEST_ASSERT_EQUAL_STRING("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
                             hmacHex(key, "Hi There").c_str());
}

static void test_hmac_rfc4231_case_2(void) {
    /* Short key, longer message. */
    TEST_ASSERT_EQUAL_STRING("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
                             hmacHex("Jefe", "what do ya want for nothing?").c_str());
}

static void test_hmac_rfc4231_case_3(void) {
    const std::string key(20, '\xaa');
    const std::string msg(50, '\xdd');
    TEST_ASSERT_EQUAL_STRING("773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe",
                             hmacHex(key, msg).c_str());
}

static void test_hmac_rfc4231_case_4(void) {
    std::string key;
    for (int i = 1; i <= 25; i++) {
        key += static_cast<char>(i);
    }
    const std::string msg(50, '\xcd');
    TEST_ASSERT_EQUAL_STRING("82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b",
                             hmacHex(key, msg).c_str());
}

static void test_hmac_with_a_key_longer_than_the_block(void) {
    /* RFC 4231 case 6. A 131-byte key must be hashed down first; getting this
     * wrong is silent, because both ends would do it the same wrong way — it
     * only shows up against someone else's implementation, i.e. here. */
    const std::string key(131, '\xaa');
    TEST_ASSERT_EQUAL_STRING(
            "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54",
            hmacHex(key, "Test Using Larger Than Block-Size Key - Hash Key First").c_str());
}

static void test_hmac_with_a_long_key_and_a_long_message(void) {
    /* RFC 4231 case 7. */
    const std::string key(131, '\xaa');
    const std::string msg =
            "This is a test using a larger than block-size key and a larger than block-size data. "
            "The key needs to be hashed before being used by the HMAC algorithm.";
    TEST_ASSERT_EQUAL_STRING("9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2",
                             hmacHex(key, msg).c_str());
}

static void test_hmac_with_an_exactly_block_sized_key(void) {
    /* 64 bytes: neither padded nor hashed. The boundary between the two
     * branches, and the one a length comparison with the wrong operator gets
     * wrong. Cross-checked against Python's hmac. */
    const std::string key(64, '\xaa');
    TEST_ASSERT_EQUAL_STRING("ce3c639dcb9d8baae5d44c3b8b5e233faab4d1860e07489af5c84f213998bd79",
                             hmacHex(key, "x").c_str());
}

/* ─── The proof itself ───────────────────────────────────────────────────── */

static const char* CODE = "correct-horse-battery";

static void test_the_same_inputs_give_the_same_proof(void) {
    uint8_t a[PAIR_PROOF_LEN], b[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0200, 1, a);
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0200, 1, b);
    TEST_ASSERT_TRUE(pairProofMatches(a, b));
}

static void test_a_different_code_gives_a_different_proof(void) {
    uint8_t mine[PAIR_PROOF_LEN], theirs[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0200, 1, mine);
    pairComputeProof("a-different-code-entirely", 0xDEADBEEF, 0x01, 0x0200, 1, theirs);
    TEST_ASSERT_FALSE(pairProofMatches(mine, theirs));
}

static void test_the_proof_is_bound_to_the_nonce(void) {
    /* Otherwise one captured tag would be valid for every future pairing of
     * that device. */
    uint8_t a[PAIR_PROOF_LEN], b[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0x11111111, 0x01, 0x0200, 1, a);
    pairComputeProof(CODE, 0x22222222, 0x01, 0x0200, 1, b);
    TEST_ASSERT_FALSE(pairProofMatches(a, b));
}

static void test_every_bit_of_the_nonce_is_bound(void) {
    /*
     * "Changing the nonce changes the proof" is too weak a check: it passes
     * even if only the top byte is mixed in, and a proof that ignored the
     * other 24 bits could be replayed across sixteen million nonces.
     *
     * Flip each bit on its own instead. Any bit the derivation drops shows up
     * here as a collision with the unmodified proof.
     */
    const uint32_t base_nonce = 0x5A5A5A5A;
    uint8_t base[PAIR_PROOF_LEN];
    pairComputeProof(CODE, base_nonce, 0x01, 0x0200, 1, base);

    for (int bit = 0; bit < 32; bit++) {
        uint8_t flipped[PAIR_PROOF_LEN];
        pairComputeProof(CODE, base_nonce ^ (1u << bit), 0x01, 0x0200, 1, flipped);
        if (pairProofMatches(base, flipped)) {
            char msg[64];
            std::snprintf(msg, sizeof(msg), "nonce bit %d does not affect the proof", bit);
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

static void test_every_bit_of_the_firmware_version_is_bound(void) {
    /* Same argument, and fw_version is two bytes — exactly the field where
     * only writing one of them would go unnoticed. */
    uint8_t base[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0000, 1, base);

    for (int bit = 0; bit < 16; bit++) {
        uint8_t flipped[PAIR_PROOF_LEN];
        pairComputeProof(CODE, 0xDEADBEEF, 0x01, static_cast<uint16_t>(1u << bit), 1, flipped);
        if (pairProofMatches(base, flipped)) {
            char msg[72];
            std::snprintf(msg, sizeof(msg), "fw_version bit %d does not affect the proof", bit);
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

static void test_every_bit_of_the_device_type_is_bound(void) {
    uint8_t base[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0xDEADBEEF, 0x00, 0x0200, 1, base);

    for (int bit = 0; bit < 8; bit++) {
        uint8_t flipped[PAIR_PROOF_LEN];
        pairComputeProof(CODE, 0xDEADBEEF, static_cast<uint8_t>(1u << bit), 0x0200, 1, flipped);
        if (pairProofMatches(base, flipped)) {
            char msg[72];
            std::snprintf(msg, sizeof(msg), "device_type bit %d does not affect the proof", bit);
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

static void test_the_proof_is_bound_to_the_device_type(void) {
    /* A tag overheard from a light must not let something claim to be a lock:
     * the two get very different commands. */
    uint8_t as_light[PAIR_PROOF_LEN], as_lock[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0200, 1, as_light);
    pairComputeProof(CODE, 0xDEADBEEF, 0x07, 0x0200, 1, as_lock);
    TEST_ASSERT_FALSE(pairProofMatches(as_light, as_lock));
}

static void test_the_proof_is_bound_to_the_firmware_and_hardware(void) {
    uint8_t base[PAIR_PROOF_LEN], other_fw[PAIR_PROOF_LEN], other_hw[PAIR_PROOF_LEN];
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0200, 1, base);
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0201, 1, other_fw);
    pairComputeProof(CODE, 0xDEADBEEF, 0x01, 0x0200, 2, other_hw);
    TEST_ASSERT_FALSE(pairProofMatches(base, other_fw));
    TEST_ASSERT_FALSE(pairProofMatches(base, other_hw));
}

static void test_no_code_gives_no_proof(void) {
    /* All-zero is what an unconfigured device sends, and it must not
     * accidentally verify against anything. */
    uint8_t none[PAIR_PROOF_LEN];
    std::memset(none, 0xFF, sizeof(none));
    pairComputeProof(nullptr, 0xDEADBEEF, 0x01, 0x0200, 1, none);
    const uint8_t zero[PAIR_PROOF_LEN] = {0, 0, 0, 0};
    TEST_ASSERT_EQUAL_MEMORY(zero, none, PAIR_PROOF_LEN);

    std::memset(none, 0xFF, sizeof(none));
    pairComputeProof("", 0xDEADBEEF, 0x01, 0x0200, 1, none);
    TEST_ASSERT_EQUAL_MEMORY(zero, none, PAIR_PROOF_LEN);
}

static void test_proofs_spread_across_the_whole_range(void) {
    /* A tag that only ever varies in one byte would look like it worked while
     * offering 8 bits of protection. Hash 256 nonces and check every byte
     * position takes many different values. */
    bool seen[PAIR_PROOF_LEN][256];
    std::memset(seen, 0, sizeof(seen));
    for (uint32_t i = 0; i < 256; i++) {
        uint8_t p[PAIR_PROOF_LEN];
        pairComputeProof(CODE, 0x1000 + i, 0x01, 0x0200, 1, p);
        for (int b = 0; b < PAIR_PROOF_LEN; b++) {
            seen[b][p[b]] = true;
        }
    }
    for (int b = 0; b < PAIR_PROOF_LEN; b++) {
        int distinct = 0;
        for (int v = 0; v < 256; v++) {
            distinct += seen[b][v] ? 1 : 0;
        }
        /* 256 draws from 256 buckets leaves ~162 distinct on average; well
         * under that means the byte is not really varying. */
        TEST_ASSERT_TRUE(distinct > 100);
    }
}

/* ─── Comparison ─────────────────────────────────────────────────────────── */

static void test_matching_proofs_compare_equal(void) {
    const uint8_t a[PAIR_PROOF_LEN] = {1, 2, 3, 4};
    const uint8_t b[PAIR_PROOF_LEN] = {1, 2, 3, 4};
    TEST_ASSERT_TRUE(pairProofMatches(a, b));
}

static void test_a_difference_anywhere_fails(void) {
    /* Including in the last byte — a compare that stopped early would pass
     * three of these four. */
    for (int i = 0; i < PAIR_PROOF_LEN; i++) {
        uint8_t a[PAIR_PROOF_LEN] = {1, 2, 3, 4};
        uint8_t b[PAIR_PROOF_LEN] = {1, 2, 3, 4};
        b[i]                      = static_cast<uint8_t>(b[i] ^ 0x80);
        TEST_ASSERT_FALSE(pairProofMatches(a, b));
    }
}

static void test_a_null_proof_never_matches(void) {
    const uint8_t a[PAIR_PROOF_LEN] = {0, 0, 0, 0};
    TEST_ASSERT_FALSE(pairProofMatches(a, nullptr));
    TEST_ASSERT_FALSE(pairProofMatches(nullptr, a));
    TEST_ASSERT_FALSE(pairProofMatches(nullptr, nullptr));
}

/* ─── Code validation ────────────────────────────────────────────────────── */

static void test_a_reasonable_code_is_accepted(void) {
    TEST_ASSERT_TRUE(installCodeIsValid("hunter2-hunter2"));
    TEST_ASSERT_TRUE(installCodeIsValid(std::string(INSTALL_CODE_MIN, 'x').c_str()));
    TEST_ASSERT_TRUE(installCodeIsValid(std::string(INSTALL_CODE_MAX, 'x').c_str()));
}

static void test_a_short_code_is_refused(void) {
    /* Below the floor it is theatre: a four-character code is guessable by
     * hand, and having "a code" would stop anyone looking harder. */
    TEST_ASSERT_FALSE(installCodeIsValid(""));
    TEST_ASSERT_FALSE(installCodeIsValid("abc"));
    TEST_ASSERT_FALSE(installCodeIsValid(std::string(INSTALL_CODE_MIN - 1, 'x').c_str()));
}

static void test_an_over_long_code_is_refused(void) {
    /* It would be silently truncated on the way into NVS, and a code that
     * does not round-trip is a code that stops working after a reboot. */
    TEST_ASSERT_FALSE(installCodeIsValid(std::string(INSTALL_CODE_MAX + 1, 'x').c_str()));
}

static void test_a_null_code_is_refused(void) {
    TEST_ASSERT_FALSE(installCodeIsValid(nullptr));
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_sha256_of_the_empty_string);
    RUN_TEST(test_sha256_of_abc);
    RUN_TEST(test_sha256_of_the_two_block_example);
    RUN_TEST(test_sha256_of_a_million_a);
    RUN_TEST(test_sha256_is_the_same_whatever_the_chunking);
    RUN_TEST(test_sha256_at_the_block_boundaries);

    RUN_TEST(test_hmac_rfc4231_case_1);
    RUN_TEST(test_hmac_rfc4231_case_2);
    RUN_TEST(test_hmac_rfc4231_case_3);
    RUN_TEST(test_hmac_rfc4231_case_4);
    RUN_TEST(test_hmac_with_a_key_longer_than_the_block);
    RUN_TEST(test_hmac_with_a_long_key_and_a_long_message);
    RUN_TEST(test_hmac_with_an_exactly_block_sized_key);

    RUN_TEST(test_the_same_inputs_give_the_same_proof);
    RUN_TEST(test_a_different_code_gives_a_different_proof);
    RUN_TEST(test_the_proof_is_bound_to_the_nonce);
    RUN_TEST(test_every_bit_of_the_nonce_is_bound);
    RUN_TEST(test_every_bit_of_the_firmware_version_is_bound);
    RUN_TEST(test_every_bit_of_the_device_type_is_bound);
    RUN_TEST(test_the_proof_is_bound_to_the_device_type);
    RUN_TEST(test_the_proof_is_bound_to_the_firmware_and_hardware);
    RUN_TEST(test_no_code_gives_no_proof);
    RUN_TEST(test_proofs_spread_across_the_whole_range);

    RUN_TEST(test_matching_proofs_compare_equal);
    RUN_TEST(test_a_difference_anywhere_fails);
    RUN_TEST(test_a_null_proof_never_matches);

    RUN_TEST(test_a_reasonable_code_is_accepted);
    RUN_TEST(test_a_short_code_is_refused);
    RUN_TEST(test_an_over_long_code_is_refused);
    RUN_TEST(test_a_null_code_is_refused);

    return UNITY_END();
}
