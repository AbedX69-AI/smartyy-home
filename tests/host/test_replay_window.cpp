/**
 * Host-side Unity tests for the anti-replay window.
 *
 * This is the check that stops a frame captured off the air being sent again to
 * repeat the action it carried — unlock the door, open the garage. It had no
 * tests, because it lived inside SecureChannel, which needs mbedTLS and NVS and
 * is therefore stubbed out in every host suite. Nothing had ever run it.
 *
 * A fail-open was sitting in it the whole time: with the table full, a frame
 * was admitted and the sender recorded nothing, so every later frame from that
 * sender skipped the check too — permanently. The registry allows 256 devices
 * and the table held 32.
 *
 * The counter is only trusted here because the GCM tag has already verified, so
 * these tests assume authenticity and check ordering, which is all this class
 * is responsible for.
 */
#include <cstdint>

#include "unity.h"

#include "replay_window.h"

static ReplayWindow w;

void setUp(void) {
    w.clear();
}
void tearDown(void) {}

/* ─── The basic rule ─────────────────────────────────────────────────────── */

static void test_a_first_frame_from_a_new_sender_is_admitted(void) {
    /* There is nothing to compare against yet, so it becomes the baseline. */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 500));
    TEST_ASSERT_TRUE(w.isTracked(0xAAAA0001));
    TEST_ASSERT_EQUAL_UINT64(500, w.lastCounter(0xAAAA0001));
}

static void test_the_same_counter_twice_is_a_replay(void) {
    /* A counter is consumed by the frame that carried it. Seeing it again means
     * the second one is a copy — which is exactly the attack. */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 500));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 500));
}

static void test_an_older_counter_is_rejected(void) {
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 500));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 499));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 0));
}

static void test_a_newer_counter_is_admitted(void) {
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 500));
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 501));
    TEST_ASSERT_EQUAL_UINT64(501, w.lastCounter(0xAAAA0001));
}

static void test_gaps_are_fine(void) {
    /* Counters are monotonic, not contiguous: a sender skips a block of them
     * after a reboot so it can never reuse one, and frames get lost on the air
     * anyway. Requiring +1 would wedge the link. */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 10));
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 5000));
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 1000000));
}

static void test_a_rejected_frame_does_not_move_the_mark(void) {
    /* Otherwise a replayed old frame would drag the high-water mark backwards
     * and open the window for everything between. */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 500));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 100));
    TEST_ASSERT_EQUAL_UINT64(500, w.lastCounter(0xAAAA0001));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 400));
}

/* ─── Senders are independent ────────────────────────────────────────────── */

static void test_senders_do_not_share_a_counter(void) {
    /* Every node keeps its own sequence, and they are nowhere near each other:
     * one node's counter must never gate another's. */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 900000));
    TEST_ASSERT_TRUE(w.admit(0xBBBB0002, 5));
    TEST_ASSERT_TRUE(w.admit(0xBBBB0002, 6));
    TEST_ASSERT_EQUAL_UINT64(900000, w.lastCounter(0xAAAA0001));
    TEST_ASSERT_EQUAL_UINT64(6, w.lastCounter(0xBBBB0002));
}

static void test_a_replay_from_one_sender_does_not_affect_another(void) {
    w.admit(0xAAAA0001, 100);
    w.admit(0xBBBB0002, 100);
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 100));
    TEST_ASSERT_TRUE(w.admit(0xBBBB0002, 101));
}

static void test_many_senders_are_tracked_separately(void) {
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        TEST_ASSERT_TRUE(w.admit(0x1000 + i, 10));
    }
    TEST_ASSERT_EQUAL_size_t(ReplayWindow::MAX_PEERS, w.tracked());
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        TEST_ASSERT_FALSE(w.admit(0x1000 + i, 10)); /* each still remembered */
    }
}

/* ─── A full table ───────────────────────────────────────────────────────── */

static void test_a_full_table_evicts_rather_than_giving_up(void) {
    /*
     * The bug this class was extracted for. Admitting an untracked sender is
     * not a one-off lapse: with no slot, every frame it ever sends also skips
     * the check. A house with more devices than slots quietly had no replay
     * protection on the extras, for good.
     */
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x1000 + i, 10);
    }
    TEST_ASSERT_EQUAL_UINT32(0, w.evictions());

    const uint32_t newcomer = 0x9999;
    TEST_ASSERT_TRUE(w.admit(newcomer, 10));
    TEST_ASSERT_EQUAL_UINT32(1, w.evictions());

    /* The newcomer got a real slot, so it is checked from now on. */
    TEST_ASSERT_TRUE(w.isTracked(newcomer));
    TEST_ASSERT_FALSE(w.admit(newcomer, 10));
    TEST_ASSERT_EQUAL_size_t(ReplayWindow::MAX_PEERS, w.tracked());
}

static void test_the_sender_heard_from_longest_ago_is_the_one_evicted(void) {
    /* A device that is still talking keeps its protection; one that has gone
     * quiet is the cheapest thing to forget. */
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x1000 + i, 10);
    }
    /* Everyone speaks again except the very first. */
    for (uint32_t i = 1; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x1000 + i, 11);
    }

    w.admit(0x9999, 10);

    TEST_ASSERT_FALSE(w.isTracked(0x1000)); /* the quiet one went */
    for (uint32_t i = 1; i < ReplayWindow::MAX_PEERS; i++) {
        TEST_ASSERT_TRUE(w.isTracked(0x1000 + i));
    }
}

static void test_an_evicted_sender_starts_over_rather_than_being_blocked(void) {
    /* Losing a slot must not lock a device out. It comes back as a stranger,
     * which is the same position the receiver is in after a reboot. */
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x1000 + i, 100);
    }
    for (uint32_t i = 1; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x1000 + i, 101);
    }
    w.admit(0x9999, 10); /* evicts 0x1000 */

    TEST_ASSERT_TRUE(w.admit(0x1000, 50)); /* readmitted, even going backwards */
    TEST_ASSERT_TRUE(w.isTracked(0x1000));
}

static void test_the_table_holds_more_than_a_house_would_ever_have(void) {
    /* Eviction is meant to be an edge that never fires. MAX_DEVICES_PER_ROOM is
     * 32 and a controller hears the whole house, so a 32-slot table was too
     * small by construction. */
    TEST_ASSERT_TRUE(ReplayWindow::MAX_PEERS >= 64);
}

/* ─── Boundaries ─────────────────────────────────────────────────────────── */

static void test_a_counter_of_zero_is_usable(void) {
    /* Nothing reserves zero, so it must not read as "no counter recorded". */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 0));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 0));
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 1));
}

static void test_the_largest_counter_is_usable(void) {
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, UINT64_MAX));
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, UINT64_MAX));
    /* And nothing wraps past it. */
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 0));
}

static void test_a_device_id_of_zero_is_a_sender_like_any_other(void) {
    TEST_ASSERT_TRUE(w.admit(0, 10));
    TEST_ASSERT_FALSE(w.admit(0, 10));
    TEST_ASSERT_TRUE(w.isTracked(0));
}

static void test_clearing_forgets_everyone(void) {
    /* What a reboot does — and the reason a captured frame replays after one.
     * Recorded here so the limitation is visible in the tests rather than only
     * in a document. */
    w.admit(0xAAAA0001, 5000);
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 5000));

    w.clear();

    TEST_ASSERT_EQUAL_size_t(0, w.tracked());
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 5000)); /* the replay now lands */
}

/* ─── Surviving a reboot ─────────────────────────────────────────────────
 *
 * The marks used to live only in RAM, so a power cut wiped them and a captured
 * frame replayed cleanly on the other side. They are written to flash now, and
 * everything below is the part of that which can be checked without one.
 */

static void test_a_snapshot_restores_every_mark(void) {
    w.admit(0xAAAA0001, 500);
    w.admit(0xBBBB0002, 900000);
    w.admit(0xCCCC0003, 7);

    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));
    TEST_ASSERT_TRUE(n > 0);

    w.clear(); /* the power cut */
    TEST_ASSERT_EQUAL_size_t(0, w.tracked());

    TEST_ASSERT_TRUE(w.deserialise(blob, n));
    TEST_ASSERT_EQUAL_size_t(3, w.tracked());
    TEST_ASSERT_EQUAL_UINT64(500, w.lastCounter(0xAAAA0001));
    TEST_ASSERT_EQUAL_UINT64(900000, w.lastCounter(0xBBBB0002));
    TEST_ASSERT_EQUAL_UINT64(7, w.lastCounter(0xCCCC0003));
}

static void test_a_replay_still_fails_after_a_restore(void) {
    /* The whole point. Capture a frame, cut the power, replay it. */
    w.admit(0xAAAA0001, 5000);

    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));
    w.clear();
    TEST_ASSERT_TRUE(w.deserialise(blob, n));

    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 5000)); /* the captured frame */
    TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 4999)); /* and anything older */
    TEST_ASSERT_TRUE(w.admit(0xAAAA0001, 5001));  /* genuine traffic carries on */
}

static void test_an_empty_table_round_trips(void) {
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_TRUE(w.deserialise(blob, n));
    TEST_ASSERT_EQUAL_size_t(0, w.tracked());
}

static void test_a_full_table_round_trips(void) {
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x1000 + i, 100 + i);
    }
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));
    w.clear();
    TEST_ASSERT_TRUE(w.deserialise(blob, n));

    TEST_ASSERT_EQUAL_size_t(ReplayWindow::MAX_PEERS, w.tracked());
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        TEST_ASSERT_EQUAL_UINT64(100 + i, w.lastCounter(0x1000 + i));
    }
}

static void test_the_largest_counter_survives_the_round_trip(void) {
    /* Eight bytes, big-endian, by hand. An off-by-one in the shift would show
     * up here and nowhere else. */
    w.admit(0xAAAA0001, UINT64_MAX);
    w.admit(0xBBBB0002, 0x0123456789ABCDEFULL);

    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));
    w.clear();
    TEST_ASSERT_TRUE(w.deserialise(blob, n));

    TEST_ASSERT_EQUAL_UINT64(UINT64_MAX, w.lastCounter(0xAAAA0001));
    TEST_ASSERT_EQUAL_UINT64(0x0123456789ABCDEFULL, w.lastCounter(0xBBBB0002));
}

static void test_a_snapshot_will_not_fit_in_a_short_buffer(void) {
    uint8_t tiny[8]; /* deliberately far too small */
    TEST_ASSERT_EQUAL_size_t(0, w.serialise(tiny, sizeof(tiny)));
    TEST_ASSERT_EQUAL_size_t(0, w.serialise(nullptr, 512));
}

/* ─── Refusing a blob rather than half-loading it ────────────────────────── */

static void test_a_blob_from_another_format_is_refused(void) {
    /* Marks that are wrong can lock a device out of its own network. Starting
     * with none is merely being back where we began. */
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    w.admit(0xAAAA0001, 500);
    const size_t n = w.serialise(blob, sizeof(blob));
    blob[0]        = 99; /* a version this build does not know */

    w.clear();
    TEST_ASSERT_FALSE(w.deserialise(blob, n));
    TEST_ASSERT_EQUAL_size_t(0, w.tracked());
}

static void test_a_truncated_blob_is_refused(void) {
    w.admit(0xAAAA0001, 500);
    w.admit(0xBBBB0002, 600);
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));

    w.clear();
    /* Header says two peers; only one peer's worth of bytes follows. */
    TEST_ASSERT_FALSE(w.deserialise(blob, 2 + 12));
    TEST_ASSERT_EQUAL_size_t(0, w.tracked());
    (void)n;
}

static void test_a_blob_claiming_too_many_peers_is_refused(void) {
    /*
     * The count guard, not the length guard. Given a buffer only as big as a
     * real snapshot, a lie about the count is caught by the length check
     * instead — which is why this hands deserialise() a deliberately larger
     * buffer, so the claimed peers really would fit. Without the count guard
     * the loop then writes past the end of a fixed 64-slot array.
     */
    uint8_t big[ReplayWindow::BLOB_BYTES * 2] = {0};
    w.admit(0xAAAA0001, 500);
    w.serialise(big, ReplayWindow::BLOB_BYTES);
    big[1] = ReplayWindow::MAX_PEERS + 1;

    w.clear();
    TEST_ASSERT_FALSE(w.deserialise(big, sizeof(big)));
    TEST_ASSERT_EQUAL_size_t(0, w.tracked());
}

static void test_a_blob_claiming_exactly_the_maximum_is_accepted(void) {
    /* The boundary the guard sits on: MAX_PEERS is a legal count, one more is
     * not. An off-by-one here would refuse a full house's marks on every boot
     * and quietly drop back to no protection at all. */
    for (uint32_t i = 0; i < ReplayWindow::MAX_PEERS; i++) {
        w.admit(0x2000 + i, 10 + i);
    }
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));
    TEST_ASSERT_EQUAL_UINT8(ReplayWindow::MAX_PEERS, blob[1]);

    w.clear();
    TEST_ASSERT_TRUE(w.deserialise(blob, n));
    TEST_ASSERT_EQUAL_size_t(ReplayWindow::MAX_PEERS, w.tracked());
}

static void test_an_empty_or_null_blob_is_refused(void) {
    /* First boot: nothing in flash yet. Must read as "no marks", not as a
     * corrupt table worth complaining about. */
    uint8_t blob[1] = {0};
    TEST_ASSERT_FALSE(w.deserialise(blob, 0));
    TEST_ASSERT_FALSE(w.deserialise(blob, 1));
    TEST_ASSERT_FALSE(w.deserialise(nullptr, 512));
}

/* ─── When to write ──────────────────────────────────────────────────────── */

static void test_a_quiet_network_costs_no_writes(void) {
    /* Nothing has changed, so there is nothing to write however long it has
     * been. A device that heard nothing all night should not have spent the
     * night writing to flash. */
    w.markPersisted(1000);
    TEST_ASSERT_FALSE(w.shouldPersist(1000 + 10LL * 60 * 1000000));
}

static void test_the_first_change_after_a_boot_is_written_at_once(void) {
    /* The interval measures from the last write, and after a boot there has
     * not been one — so the first mark should not wait five minutes to be
     * safe. */
    w.admit(0xAAAA0001, 1);
    TEST_ASSERT_TRUE(w.shouldPersist(1));
}

static void test_further_changes_wait_for_the_interval(void) {
    w.admit(0xAAAA0001, 1);
    w.markPersisted(1000000);

    w.admit(0xAAAA0001, 2);
    TEST_ASSERT_FALSE(w.shouldPersist(1000000 + 60LL * 1000000));     /* a minute later */
    TEST_ASSERT_TRUE(w.shouldPersist(1000000 + 10LL * 60 * 1000000)); /* ten */
}

static void test_a_rejected_frame_does_not_make_the_table_dirty(void) {
    /* A flood of replays is exactly when an attacker would like the device to
     * be busy writing to flash. Rejected frames change nothing, so they cost
     * nothing. */
    w.admit(0xAAAA0001, 500);
    w.markPersisted(1000000);

    for (int i = 0; i < 100; i++) {
        TEST_ASSERT_FALSE(w.admit(0xAAAA0001, 500));
    }
    TEST_ASSERT_FALSE(w.shouldPersist(1000000 + 60LL * 60 * 1000000));
}

static void test_a_restored_table_is_not_immediately_rewritten(void) {
    /* It matches flash by definition; writing it straight back would burn a
     * cycle on every boot. */
    w.admit(0xAAAA0001, 500);
    uint8_t blob[ReplayWindow::BLOB_BYTES];
    const size_t n = w.serialise(blob, sizeof(blob));

    w.clear();
    TEST_ASSERT_TRUE(w.deserialise(blob, n));
    TEST_ASSERT_FALSE(w.shouldPersist(60LL * 60 * 1000000));
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_a_first_frame_from_a_new_sender_is_admitted);
    RUN_TEST(test_the_same_counter_twice_is_a_replay);
    RUN_TEST(test_an_older_counter_is_rejected);
    RUN_TEST(test_a_newer_counter_is_admitted);
    RUN_TEST(test_gaps_are_fine);
    RUN_TEST(test_a_rejected_frame_does_not_move_the_mark);

    RUN_TEST(test_senders_do_not_share_a_counter);
    RUN_TEST(test_a_replay_from_one_sender_does_not_affect_another);
    RUN_TEST(test_many_senders_are_tracked_separately);

    RUN_TEST(test_a_full_table_evicts_rather_than_giving_up);
    RUN_TEST(test_the_sender_heard_from_longest_ago_is_the_one_evicted);
    RUN_TEST(test_an_evicted_sender_starts_over_rather_than_being_blocked);
    RUN_TEST(test_the_table_holds_more_than_a_house_would_ever_have);

    RUN_TEST(test_a_counter_of_zero_is_usable);
    RUN_TEST(test_the_largest_counter_is_usable);
    RUN_TEST(test_a_device_id_of_zero_is_a_sender_like_any_other);
    RUN_TEST(test_clearing_forgets_everyone);

    RUN_TEST(test_a_snapshot_restores_every_mark);
    RUN_TEST(test_a_replay_still_fails_after_a_restore);
    RUN_TEST(test_an_empty_table_round_trips);
    RUN_TEST(test_a_full_table_round_trips);
    RUN_TEST(test_the_largest_counter_survives_the_round_trip);
    RUN_TEST(test_a_snapshot_will_not_fit_in_a_short_buffer);
    RUN_TEST(test_a_blob_from_another_format_is_refused);
    RUN_TEST(test_a_truncated_blob_is_refused);
    RUN_TEST(test_a_blob_claiming_too_many_peers_is_refused);
    RUN_TEST(test_a_blob_claiming_exactly_the_maximum_is_accepted);
    RUN_TEST(test_an_empty_or_null_blob_is_refused);
    RUN_TEST(test_a_quiet_network_costs_no_writes);
    RUN_TEST(test_the_first_change_after_a_boot_is_written_at_once);
    RUN_TEST(test_further_changes_wait_for_the_interval);
    RUN_TEST(test_a_rejected_frame_does_not_make_the_table_dirty);
    RUN_TEST(test_a_restored_table_is_not_immediately_rewritten);

    return UNITY_END();
}
