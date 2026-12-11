/* Compatibility pins against the current counterparties (2026-12-11).
 *
 * These tests do not test Mjolnir against itself. Each one pins a contract
 * Mjolnir consumes from another Wet Wafer Works tree, in the shape that
 * tree emits today, so a drift on either side fails loudly here instead of
 * silently in the field:
 *
 * 1. pchie.research.v1 run logs, as emitted by bolt-pch-ie at
 *    77e66219c462d1c900e35cfb8539e5d962740802 (src/research/maze_advisor.c
 *    and the side-log chain in src/harness/harness_core.c). The record
 *    bodies below copy the current emitter field for field, including the
 *    fields Mjolnir does not read (the long start "flags" string, the
 *    "dynamics" field, the end record's "lessons" and "go_explore"). The
 *    chain is the documented one: SHA-256 over the body with ,"prev"
 *    appended, the digest carried in ,"sha256". Verified against real
 *    logs captured from the current bolt test_research on 2026-12-11:
 *    both logs verify under bolt's pchie_research_tool and load here.
 *
 * 2. MJHEMI2 sample sets. The fixed set below encodes to bytes whose
 *    SHA-256 is recorded here. bolt-pch-ie's own encoder
 *    (src/hemispheres/hemi_set.c at the same commit) produced
 *    byte-identical output for the same set on 2026-12-11, and each
 *    side's parser accepted the other's bytes. If either encoder changes
 *    the format, this test fails and the format change must be made
 *    deliberately, in both trees, with FORMATS.md updated.
 *
 * 3. NTSE .nq2 packs are not a Mjolnir input format. Mjolnir's weight
 *    readers take safetensors; an .nq2 pack (NanoTensorStreamEngine-o2 at
 *    8cde15ccaeb520564f0c5e9f5928e78cfe6b2312, container v3) must be
 *    refused strictly, never misread. Verified against real current
 *    packs (uniform sfmt 2 and UDEC sfmt 2) on 2026-12-11: mj_real
 *    refuses them with "not a safetensors file".
 *
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "mj_test.h"
#include "mj_runlog.h"

#include "mjolnir/mj_hemi.h"
#include "mjolnir/mj_replay.h"
#include "mjolnir/mj_safet.h"

static int research_current_shape(void) {
    static mj_t_log l;
    char dir[MJ_PATH_MAX], path[MJ_PATH_MAX];
    mj_budget b;
    mj_replay_run run;
    char err[MJ_REPLAY_ERR_MAX];
    mj_status st;

    memset(&l, 0, sizeof l);
    memset(l.prev, '0', 64);
    /* Bodies copied from the current bolt emitter (see the header note). */
    mj_t_emit(&l, "\"format\":\"pchie.research.v1\",\"event\":\"start\",\"flags\":\"research.v2 go_explore=1 "
                  "smt=0 smt_binary=- step_scorer=0 step_scorer_mode=record tot=0 tot_breadth=3 tot_depth=2 "
                  "reflexion=0 lookahead=0 lookahead_depth=3 dynamics=- log=set lessons=- "
                  "ctx=1024\",\"dynamics\":\"-\"");
    mj_t_emit(&l, "\"format\":\"pchie.research.v1\",\"event\":\"advise\",\"decision\":1,\"task\":5,\"x\":0,"
                  "\"y\":0,\"key\":0,\"open\":4,\"proposals\":[[8,524288,1]],\"scores\":[]");
    mj_t_emit(&l, "\"format\":\"pchie.research.v1\",\"event\":\"decided\",\"decision\":1,\"token\":8");
    mj_t_emit(&l, "\"format\":\"pchie.research.v1\",\"event\":\"transition\",\"state\":8590065664,"
                  "\"action\":2,\"next\":8590065668,\"reward_q20\":1048576,\"ok\":1");
    mj_t_emit(&l, "\"format\":\"pchie.research.v1\",\"event\":\"end\",\"decisions\":1,\"lessons\":0,"
                  "\"go_explore\":1");

    mj_t_dir(dir, sizeof dir, "compat_pchie");
    (void)mj_fs_mkdir(dir);
    if (mj_path_join(path, sizeof path, dir, "current.jsonl") != MJ_OK) return 0;
    (void)mj_fs_remove(path);
    if (mj_fs_write_atomic(path, l.buf, l.n, 1) != MJ_OK) return 0;

    mj_budget_init(&b, 64u << 20);
    st = mj_replay_load(path, &b, &run, err);
    CHECK(st == MJ_OK);
    if (st != MJ_OK) {
        fprintf(stderr, "  current-shape log refused: %s\n", err);
        return 0;
    }
    CHECK(run.ended == 1);
    CHECK_EQ(run.n_steps, 1u);
    /* The one transition earned the full reward: productive, full credit. */
    CHECK_EQ(mj_replay_score_bp(&run), 10000u);
    mj_replay_free(&run);
    return 1;
}

static int hemi_golden_vector(void) {
    mj_budget b;
    mj_hemi_header h;
    mj_hemi_set s;
    uint8_t *buf = NULL;
    size_t len = 0;
    uint8_t sha[MJ_SHA256_LEN];
    char hex[MJ_SHA256_HEX];
    uint32_t k;
    int i;

    mj_budget_init(&b, 64u << 20);
    memset(&h, 0, sizeof h);
    h.round = 7;
    h.pass = 1;
    h.actor_side = MJ_HEMI_LEFT;
    h.world = MJ_HEMI_WORLD_GRID_MAZE;
    h.n_features = 4;
    h.n_actions = 4;
    h.purpose = MJ_HEMI_HOLDOUT;
    h.seed = 1234567890123ULL;
    for (i = 0; i < 32; i++) {
        h.actor[i] = (uint8_t)(0xA0 + i);
        h.observer[i] = (uint8_t)(0x50 + i);
    }
    mj_hemi_set_init(&s, &b, &h);
    for (k = 0; k < 2; k++) {
        mj_hemi_record r;
        memset(&r, 0, sizeof r);
        r.episode = k;
        r.step = (uint16_t)(k * 3);
        r.actor_move = 1;
        r.grade = 1;
        r.verdict.choice = 1;
        r.verdict.reason = MJ_HEMI_AGREE;
        r.verdict.score_bp = 2500;
        r.verdict.confidence_bp = 4000;
        r.features[0] = -3;
        r.features[1] = 7;
        r.features[2] = 0;
        r.features[3] = 12;
        r.actor_probs[0] = 1000;
        r.actor_probs[1] = 60000;
        r.actor_probs[2] = 3000;
        r.actor_probs[3] = 1535;
        r.watcher_probs[0] = 2000;
        r.watcher_probs[1] = 58000;
        r.watcher_probs[2] = 4000;
        r.watcher_probs[3] = 1535;
        CHECK_ST(mj_hemi_set_add(&s, &r), MJ_OK);
    }
    CHECK_ST(mj_hemi_encode(&s, &b, &buf, &len), MJ_OK);
    CHECK_EQ(len, 228u);
    mj_sha256(buf, len, sha);
    mj_hex_encode(sha, MJ_SHA256_LEN, hex);
    /* The cross-implementation digest: bolt's encoder at 77e6621 produced
     * these exact bytes for this exact set (see the header note). */
    CHECK(strcmp(hex, "954319f4414b87f2061b26163975c49dafe8e7223491ff6deec1db436a000997") == 0);
    free(buf);
    mj_hemi_set_free(&s);
    return 1;
}

static int nq2_refused(void) {
    /* The head of a real .nq2 container v3 pack: magic "NQ2\0", version 3. */
    static const uint8_t head[32] = {'N', 'Q', '2', 0, 3, 0, 0, 0, 0x80, 0, 0, 0, 0, 1, 0, 0,
                                     0, 0, 1, 0x5c, 0, 0, 0, 0, 0, 2, 0xb8, 0, 0, 0, 0, 0};
    char dir[MJ_PATH_MAX], path[MJ_PATH_MAX];
    mj_budget b;
    mj_st_header out;
    mj_status st;

    mj_t_dir(dir, sizeof dir, "compat_pchie");
    (void)mj_fs_mkdir(dir);
    if (mj_path_join(path, sizeof path, dir, "pack.nq2") != MJ_OK) return 0;
    (void)mj_fs_remove(path);
    if (mj_fs_write_atomic(path, head, sizeof head, 1) != MJ_OK) return 0;
    mj_budget_init(&b, 64u << 20);
    st = mj_st_read_header(path, &b, &out);
    CHECK(st != MJ_OK);
    return 1;
}

int main(void) {
    (void)research_current_shape();
    (void)hemi_golden_vector();
    (void)nq2_refused();
    return mj_t_done("test_compat_pchie");
}
