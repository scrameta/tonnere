/*
 * test_sd_media.c — the SD media lifecycle state machine, end to end.
 *
 * This is the suite that earns the Phase 3 acceptance gate on Linux: it drives
 * the SAME sd_media_poll() the sdlife thread runs on the board, against the host
 * fake card, and checks the things that actually bite on hardware —
 *
 *   insert -> debounce -> mount -> usable through SimpleFile
 *   suspend/resume barrier (the thing that makes teardown safe)
 *   removal invalidates open handles instead of crashing
 *   write-protect tab -> volume mounted read-only
 *   a card that fails to initialise retries after a re-insert
 *   repeated insert/remove with no stuck state and no leaked open files
 *
 * The fake card is a RAM image (Platform/sd_media_hw_host.c); presence,
 * write-protect and init failure are plain setters, so every scenario is
 * deterministic — no human with a card reader required.
 */
#include "sd_media.h"
#include "sd_media_hw_host.h"
#include "simplefile.h"
#include "simpledir.h"
#include "simplefile_filex.h"
#include "app_threads.h"     /* EVT_SD_INSERTED / EVT_SD_REMOVED */
#include "test_harness.h"
#include "fx_api.h"
#include "tx_api.h"

#include <stdlib.h>
#include <string.h>

#define ARENA_BYTES (8u * 1024u)
static uint8_t              s_arena[ARENA_BYTES];
static TX_EVENT_FLAGS_GROUP s_grp;
static int                  s_grp_created;

/* The FX_MEDIA the state machine mounts, reached through the host adapter so the
 * test can create files on the card behind FileX's back (as test_simplefile does). */
static FX_MEDIA *card(void) { return (FX_MEDIA *)sd_media_hw_host()->media; }

/* Run the state machine to a settled state: one poll per debounce interval, plus
 * a spare so a transition that completed this round is observed. */
static void settle(void) {
    for (int i = 0; i < SD_MEDIA_DEBOUNCE_POLLS + 1; i++) sd_media_poll();
}

static void attach_clean(void) {
    if (!s_grp_created) { tx_event_flags_create(&s_grp, "sd_test"); s_grp_created = 1; }
    simplefile_init_lock();
    sd_media_attach(sd_media_hw_host(), s_arena, (int)sizeof s_arena, &s_grp);
    host_sd_set_image(NULL);        /* fresh blank RAM card each test */
    host_sd_set_present(0);
    host_sd_set_wp(0);
    host_sd_set_init_fail(0);
    sd_media_poll();                /* observe "absent" */
}

/* Pull the card and let the state machine finish the teardown. */
static void pull_card(void) {
    host_sd_set_present(0);
    settle();
}

static void insert_card(void) {
    host_sd_set_present(1);
    settle();
}

/* ---- tests ---- */

static void test_starts_absent(void) {
    attach_clean();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_ABSENT);
    CHECK(sd_media_hw_stable());
    CHECK(simplefile_media_suspended() == 1);   /* nothing to use yet */
}

static void test_debounce_before_mount(void) {
    attach_clean();
    host_sd_set_present(1);
    sd_media_poll();
    /* First sighting only starts the debounce window: no init attempted yet. */
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_DEBOUNCING);
    CHECK_EQ_U32((uint32_t)sd_media_init_calls(), 0);
    settle();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_MOUNTED);
    CHECK_EQ_U32((uint32_t)sd_media_init_calls(), 1);
    CHECK(simplefile_media_suspended() == 0);
    pull_card();
}

static void test_mount_then_read_write(void) {
    attach_clean();
    insert_card();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_MOUNTED);

    /* Create a file on the card, then read and write it through SimpleFile —
     * i.e. the API the menu's file selector and the drive emulator will use. */
    CHECK(fx_file_create(card(), "BOOT.ATR") == FX_SUCCESS);
    struct SimpleFile *sf = calloc(1, (size_t)file_struct_size());
    CHECK(file_open_name("/BOOT.ATR", sf) == SimpleFile_OK);
    CHECK(file_readonly(sf) == 0);

    const char *payload = "ATR-DATA-via-sd_media";
    int wrote = 0;
    CHECK(file_write(sf, (void *)payload, (int)strlen(payload), &wrote) == SimpleFile_OK);
    CHECK_EQ_U32((uint32_t)wrote, (uint32_t)strlen(payload));
    file_write_flush();
    CHECK(file_seek(sf, 0) == SimpleFile_OK);

    char buf[64] = {0}; int got = 0;
    CHECK(file_read(sf, buf, sizeof buf, &got) == SimpleFile_OK);
    CHECK_EQ_U32((uint32_t)got, (uint32_t)strlen(payload));
    CHECK(memcmp(buf, payload, strlen(payload)) == 0);
    file_close(sf);
    free(sf);

    /* And the directory listing the menu draws comes back through the arena. */
    struct SimpleDirEntry *e = dir_entries("/");
    int found = 0;
    for (; e; e = dir_next(e)) if (!dir_is_subdir(e) && !strcmp(dir_filename(e), "BOOT.ATR")) found = 1;
    CHECK(found);
    pull_card();
}

static void test_suspend_blocks_file_ops(void) {
    attach_clean();
    insert_card();
    CHECK(fx_file_create(card(), "PAUSE.TST") == FX_SUCCESS);
    struct SimpleFile *sf = calloc(1, (size_t)file_struct_size());

    /* The barrier is the primitive the state machine relies on for safe
     * teardown; drive it directly here to pin its contract. */
    simplefile_media_suspend();
    CHECK(simplefile_media_suspended() == 1);
    /* While suspended, even open fails cleanly — this is the guarantee that lets
     * the state machine abort the media without racing a reader. */
    CHECK(file_open_name("/PAUSE.TST", sf) == SimpleFile_FAIL);
    simplefile_media_resume();
    CHECK(simplefile_media_suspended() == 0);
    CHECK(file_open_name("/PAUSE.TST", sf) == SimpleFile_OK);
    file_close(sf);
    free(sf);
    pull_card();
}

static void test_removal_kills_open_handles(void) {
    attach_clean();
    insert_card();
    CHECK(fx_file_create(card(), "HOT.ATR") == FX_SUCCESS);
    struct SimpleFile *sf = calloc(1, (size_t)file_struct_size());
    CHECK(file_open_name("/HOT.ATR", sf) == SimpleFile_OK);
    unsigned gen = simplefile_generation();

    /* Yank it while the file is open. This is the scenario that used to be a
     * use-after-abort: the handle must go stale and the read must fail. */
    pull_card();
    CHECK(simplefile_generation() > gen);
    char buf[8]; int got = 1;
    CHECK(file_read(sf, buf, sizeof buf, &got) == SimpleFile_FAIL);
    CHECK_EQ_U32((uint32_t)got, 0);
    file_close(sf);
    free(sf);

    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_ABSENT);
    CHECK(sd_media_hw_stable());
    CHECK_EQ_U32((uint32_t)sd_media_abort_calls(), 1);
    CHECK_EQ_U32((uint32_t)sd_media_deinit_calls(), 1);
    CHECK(simplefile_media_suspended() == 1);
}

static void test_write_protect_mounts_readonly(void) {
    attach_clean();
    host_sd_set_wp(1);
    insert_card();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_MOUNTED);
    CHECK(simplefile_read_only() == 1);

    CHECK(fx_file_create(card(), "RO.ATR") == FX_SUCCESS);
    struct SimpleFile *sf = calloc(1, (size_t)file_struct_size());
    CHECK(file_open_name("/RO.ATR", sf) == SimpleFile_OK);
    CHECK(file_readonly(sf) == 1);
    int wrote = 1;
    CHECK(file_write(sf, (void *)"no", 2, &wrote) == SimpleFile_FAIL);
    CHECK_EQ_U32((uint32_t)wrote, 0);
    file_close(sf);
    free(sf);

    pull_card();
    host_sd_set_wp(0);
    /* Same card, tab off: writable again, and the read-only flag must not stick. */
    insert_card();
    CHECK(simplefile_read_only() == 0);
    pull_card();
}

static void test_init_failure_retries_after_reinsert(void) {
    attach_clean();
    host_sd_set_init_fail(1);
    insert_card();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_ERROR);
    CHECK(sd_media_hw_stable());
    CHECK_EQ_U32((uint32_t)sd_media_deinit_calls(), 1);   /* cleaned up after failing */
    /* Must not thrash: sitting in FAILED retries nothing. */
    unsigned inits = sd_media_init_calls();
    for (int i = 0; i < 10; i++) sd_media_poll();
    CHECK_EQ_U32((uint32_t)sd_media_init_calls(), inits);

    /* A re-insert is the retry. */
    pull_card();
    host_sd_set_init_fail(0);
    insert_card();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_MOUNTED);
    pull_card();
}

static void test_events_published(void) {
    attach_clean();
    ULONG flags = 0;
    insert_card();
    CHECK(tx_event_flags_get(&s_grp, EVT_SD_INSERTED, TX_OR_CLEAR, &flags, TX_NO_WAIT) == TX_SUCCESS);
    CHECK(flags & EVT_SD_INSERTED);
    pull_card();
    CHECK(tx_event_flags_get(&s_grp, EVT_SD_REMOVED, TX_OR_CLEAR, &flags, TX_NO_WAIT) == TX_SUCCESS);
    CHECK(flags & EVT_SD_REMOVED);
}

/* The cheap version of the plan's 1000-cycle gate. 100 here, on a fake card, in
 * milliseconds; the same loop against real SDIO is the hardware soak. */
static void test_insert_remove_soak(void) {
    attach_clean();
    sd_media_set_log(0);        /* 100 cycles x 3 lines is noise, not evidence */
    for (int i = 0; i < 100; i++) {
        insert_card();
        if (sd_media_state() != SD_MEDIA_MOUNTED) { CHECK(0); break; }
        if (i % 10 == 0) {
            /* Touch the filesystem every so often so a leak in the open-file list
             * or the mount path shows up as a failure rather than drift. The file
             * is opened in the SAME mount that created it: removal is fx_media_abort
             * (a yank), which by design drops cached writes, so nothing written
             * before a pull is expected to survive it. */
            char name[16];
            snprintf(name, sizeof name, "S%03d.DAT", i);
            CHECK(fx_file_create(card(), name) == FX_SUCCESS);
            char path[24];
            snprintf(path, sizeof path, "/%s", name);
            struct SimpleFile *sf = calloc(1, (size_t)file_struct_size());
            CHECK(file_open_name(path, sf) == SimpleFile_OK);
            file_close(sf);
            free(sf);
        }
        pull_card();
        if (sd_media_state() != SD_MEDIA_ABSENT) { CHECK(0); break; }
    }
    sd_media_set_log(1);
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_ABSENT);
    CHECK_EQ_U32((uint32_t)sd_media_init_calls(), 100);
    CHECK_EQ_U32((uint32_t)sd_media_abort_calls(), 100);
    CHECK(sd_media_hw_stable());
}

/* A card-detect blip while mounted must not re-init the live volume: once the
 * pin reads present again the state machine goes straight back to MOUNTED. */
static void test_removal_blip_keeps_mount(void) {
    attach_clean();
    insert_card();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_MOUNTED);
    host_sd_set_present(0);
    sd_media_poll();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_DEBOUNCING);
    host_sd_set_present(1);
    settle();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_MOUNTED);
    CHECK_EQ_U32((uint32_t)sd_media_init_calls(), 1);
    CHECK_EQ_U32((uint32_t)sd_media_abort_calls(), 0);
    CHECK(simplefile_media_suspended() == 0);
    pull_card();
    CHECK_EQ_U32((uint32_t)sd_media_abort_calls(), 1);
}

/* An insertion blip that reads absent again must not run teardown on media
 * that was never mounted. */
static void test_insert_blip_no_teardown(void) {
    attach_clean();
    host_sd_set_present(1);
    sd_media_poll();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_DEBOUNCING);
    host_sd_set_present(0);
    settle();
    CHECK_EQ_U32((uint32_t)sd_media_state(), (uint32_t)SD_MEDIA_ABSENT);
    CHECK_EQ_U32((uint32_t)sd_media_init_calls(), 0);
    CHECK_EQ_U32((uint32_t)sd_media_abort_calls(), 0);
    CHECK_EQ_U32((uint32_t)sd_media_deinit_calls(), 0);
}

void run_sd_media_tests(void) {
    RUN(test_starts_absent);
    RUN(test_debounce_before_mount);
    RUN(test_mount_then_read_write);
    RUN(test_suspend_blocks_file_ops);
    RUN(test_removal_kills_open_handles);
    RUN(test_write_protect_mounts_readonly);
    RUN(test_init_failure_retries_after_reinsert);
    RUN(test_events_published);
    RUN(test_insert_remove_soak);
    RUN(test_removal_blip_keeps_mount);
    RUN(test_insert_blip_no_teardown);
    /* Leave the media unbound so later suites start clean. */
    host_sd_set_present(0);
    settle();
}
