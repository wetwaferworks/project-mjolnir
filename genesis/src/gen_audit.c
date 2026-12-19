/* Genesis miniature: validation-reuse and independent-audit
 * protocol implementation. Design: genesis/docs/AUDIT-PROTOCOL.md;
 * format: genesis/docs/JOURNAL-MAPPING.md S4 (the GREG1 companion
 * registry journal). See gen_audit.h for the contract summary.
 *
 * The companion journal is hash-chained exactly as GJN1 is: hash =
 * SHA-256 of every byte before the final "|hash"; prev = the
 * previous line's hash (64 zeros on line 1); appends verify the
 * existing chain first and refuse on a broken chain. Every record
 * cross-links to the GJN1 chain by (gjn_seq, gjn_hash) of the GJN1
 * record it belongs to ("0" / "-" when there is none) and carries
 * the originating implementation version and the acceptance-policy
 * version (GZ-01). */
#define _POSIX_C_SOURCE 200809L /* getline, gmtime_r */
#include "genesis/gen_audit.h"
#include "genesis/gen_tasks.h"

#include "mjolnir/mj_hash.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char GREG_ZERO_HASH[65] =
    "0000000000000000000000000000000000000000000000000000000000000000";

/* ---------------- small helpers ---------------- */

static void now_utc(char out[21]) {
    time_t t = time(NULL);
    struct tm tmv;
    gmtime_r(&t, &tmv);
    strftime(out, 21, "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

static int field_ok(const char *s) {
    if (!s) return 0;
    for (const char *p = s; *p; p++)
        if (*p == '|' || *p == '\n' || *p == '\r') return 0;
    return 1;
}

static void hex_of(const uint8_t dig[MJ_SHA256_LEN], char out[65]) {
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hexd[dig[i] >> 4];
        out[2 * i + 1] = hexd[dig[i] & 15];
    }
    out[64] = '\0';
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* Per-example hash: the example's contribution to the batch digest
 * of gen_learn.c (x, then xL, then xR, then the target). */
static void example_hash(const gen_example *e, char out[65]) {
    mj_sha256_ctx c;
    mj_sha256_init(&c);
    mj_sha256_update(&c, e->x, (size_t)e->T * sizeof(int32_t));
    if (e->xL)
        mj_sha256_update(&c, e->xL, (size_t)e->T * sizeof(int32_t));
    if (e->xR)
        mj_sha256_update(&c, e->xR, (size_t)e->T * sizeof(int32_t));
    mj_sha256_update(&c, &e->target, sizeof(int32_t));
    uint8_t dig[MJ_SHA256_LEN];
    mj_sha256_final(&c, dig);
    hex_of(dig, out);
}

void gen_examples_content_hash(const gen_example *ex, size_t n,
                               char out[65]) {
    mj_sha256_ctx c;
    mj_sha256_init(&c);
    for (size_t i = 0; i < n; i++) {
        mj_sha256_update(&c, ex[i].x,
                         (size_t)ex[i].T * sizeof(int32_t));
        if (ex[i].xL)
            mj_sha256_update(&c, ex[i].xL,
                             (size_t)ex[i].T * sizeof(int32_t));
        if (ex[i].xR)
            mj_sha256_update(&c, ex[i].xR,
                             (size_t)ex[i].T * sizeof(int32_t));
        mj_sha256_update(&c, &ex[i].target, sizeof(int32_t));
    }
    uint8_t dig[MJ_SHA256_LEN];
    mj_sha256_final(&c, dig);
    hex_of(dig, out);
}

void gen_dataset_content_hash(const gen_dataset *ds, char out[65]) {
    gen_examples_content_hash(ds->ex, ds->n, out);
}

/* The train-batch digest in GJN1's form (content hash + provenance
 * suffix), mirroring gen_learn.c's batch_digest so protocol abort
 * records read exactly like learn() abort records. */
static void batch_digest_str(const gen_example *batch, size_t n,
                             const char *provenance, char out[96]) {
    char h[65];
    gen_examples_content_hash(batch, n, h);
    snprintf(out, 96, "%s-%s", h, provenance);
}

static int cmp_hash65(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

/* Sorted per-example hashes of an example array (caller frees). */
static char (*sorted_example_hashes(const gen_example *ex, size_t n))
    [65] {
    if (n == 0) return NULL;
    char (*h)[65] = (char (*)[65])malloc(n * sizeof(*h));
    if (!h) return NULL;
    for (size_t i = 0; i < n; i++) example_hash(&ex[i], h[i]);
    qsort(h, n, sizeof(*h), cmp_hash65);
    return h;
}

static void exset_hash_of(char (*h)[65], size_t n, char out[65]) {
    mj_sha256_ctx c;
    mj_sha256_init(&c);
    for (size_t i = 0; i < n; i++)
        mj_sha256_update(&c, h[i], 64);
    uint8_t dig[MJ_SHA256_LEN];
    mj_sha256_final(&c, dig);
    hex_of(dig, out);
}

/* 1 when the two sorted hash sets share at least one example. */
static int hashes_intersect(char (*a)[65], size_t na, char (*b)[65],
                            size_t nb) {
    size_t i = 0, j = 0;
    while (i < na && j < nb) {
        int c = strcmp(a[i], b[j]);
        if (c == 0) return 1;
        if (c < 0) i++;
        else j++;
    }
    return 0;
}

/* ---------------- protocol formulas ---------------- */

long gen_audit_kmax(double s, size_t n_a, double b_phantom) {
    if (s <= 0.0 || n_a == 0 || b_phantom <= 0.0) return 0;
    double sigma = s / sqrt((double)n_a);
    double rate = sigma * sqrt(2.0 / 3.14159265358979323846);
    if (rate <= 0.0) return 0;
    double k = floor(b_phantom / rate);
    return k < 0.0 ? 0 : (long)k;
}

long gen_audit_n_acc(double s, size_t n_a, double delta_min,
                     long cap) {
    if (cap <= 0) cap = 100;
    if (s <= 0.0 || n_a == 0 || delta_min <= 0.0) return 1;
    double sigma = s / sqrt((double)n_a);
    double rate = sigma * sqrt(2.0 / 3.14159265358979323846);
    if (rate <= 0.0) return cap;
    long n = (long)floor(delta_min / rate);
    if (n < 1) n = 1;
    if (n > cap) n = cap;
    return n;
}

int gen_audit_verdict_fn(double G, double z_G, double dU, double z_U,
                         double delta_min, int prev_warn_larger) {
    (void)dU; /* journaled and reported; the table acts on z_U */
    if (z_G <= 2.0 || G < delta_min) return GEN_AUDIT_PASS;
    if (z_U <= -2.0) {
        /* Real improvement, inflated claims. A second consecutive
         * WARN with a larger gap escalates (S4.4). */
        if (prev_warn_larger) return GEN_AUDIT_FREEZE;
        return GEN_AUDIT_WARN;
    }
    if (z_G > 3.0) return GEN_AUDIT_FREEZE;
    /* The unnamed cell (2 < z_G <= 3, z_U > -2): WARN, documented
     * in gen_audit.h. */
    return GEN_AUDIT_WARN;
}

static const char *verdict_name(int v) {
    switch (v) {
    case GEN_AUDIT_PASS: return "PASS";
    case GEN_AUDIT_WARN: return "WARN";
    case GEN_AUDIT_FREEZE: return "FREEZE";
    case GEN_AUDIT_ESCALATE: return "ESCALATE";
    default: return "?";
    }
}

static const char *role_name(int role) {
    switch (role) {
    case GEN_DS_TRAIN: return "TRAIN";
    case GEN_DS_ACCEPT: return "ACCEPT";
    case GEN_DS_AUDIT: return "AUDIT";
    case GEN_DS_DEVELOPMENT: return "DEVELOPMENT";
    default: return "?";
    }
}

static const char *status_name(int status) {
    switch (status) {
    case GEN_DS_ACTIVE: return "active";
    case GEN_DS_RETIRED: return "retired";
    case GEN_DS_BURNED: return "burned";
    case GEN_DS_EXHAUSTED: return "exhausted";
    default: return "?";
    }
}

static int status_of(const char *s) {
    if (strcmp(s, "active") == 0) return GEN_DS_ACTIVE;
    if (strcmp(s, "retired") == 0) return GEN_DS_RETIRED;
    if (strcmp(s, "burned") == 0) return GEN_DS_BURNED;
    if (strcmp(s, "exhausted") == 0) return GEN_DS_EXHAUSTED;
    return -1;
}

static const char *access_name(int kind) {
    switch (kind) {
    case GEN_ACCESS_QUERY: return "query";
    case GEN_ACCESS_AUDIT: return "audit";
    case GEN_ACCESS_INDIRECT_TUNING: return "indirect-tuning";
    case GEN_ACCESS_INDIRECT_SELECTION: return "indirect-selection";
    case GEN_ACCESS_INDIRECT_EARLY_STOP: return "indirect-early-stop";
    case GEN_ACCESS_INDIRECT_ARCHITECTURE:
        return "indirect-architecture";
    case GEN_ACCESS_INDIRECT_INFLUENCE: return "indirect-influence";
    default: return "?";
    }
}

/* ---------------- registry state ---------------- */

typedef struct ds_entry {
    gen_dataset_info info;
    char (*ex_hashes)[65]; /* sorted per-example hashes, or NULL */
    unsigned long long reg_seq; /* companion seq of the registration */
    int milestone_stage;        /* 0 none, 1 = 50% fired, 2 = 80% */
} ds_entry;

typedef struct spend_entry {
    unsigned long long greg_seq;
    unsigned long long gjn_seq;
    char gjn_hash[65];
    char ds_id[128];
    long ordinal; /* -1 when the transaction did not accept */
    char outcome[16];
    char candidate[65];
} spend_entry;

typedef struct publish_entry {
    char digest[65];
    int granted;
    long ordinal;
} publish_entry;

struct gen_registry {
    char *path;
    char head[65];
    size_t count;
    gen_journal *gjn; /* borrowed; may be NULL */
    ds_entry *ds;
    size_t n_ds, cap_ds;
    spend_entry *spends;
    size_t n_spends, cap_spends;
    publish_entry *pubs;
    size_t n_pubs, cap_pubs;
    /* lineage state (single lineage at miniature scale) */
    int hold;
    char hold_cause[128];
    long acceptance_ordinal;
    long queries_since_audit;
    long acceptances_since_audit;
    char audit_base_digest[65];
    char last_pass_digest[65];
    unsigned long long last_audit_seq;
    int prev_warn;
    double prev_G;
    long interval_divisor; /* 1, or 2 after a WARN (S4.4) */
    int milestone_pending;
    struct { long from, to; } quar[32];
    size_t n_quar;
};

static ds_entry *find_ds(gen_registry *r, const char *id) {
    for (size_t i = 0; i < r->n_ds; i++)
        if (strcmp(r->ds[i].info.id, id) == 0) return &r->ds[i];
    return NULL;
}

static const ds_entry *find_ds_c(const gen_registry *r,
                                 const char *id) {
    for (size_t i = 0; i < r->n_ds; i++)
        if (strcmp(r->ds[i].info.id, id) == 0) return &r->ds[i];
    return NULL;
}

static int ordinal_quarantined(const gen_registry *r, long ordinal) {
    if (ordinal < 0) return 0;
    for (size_t i = 0; i < r->n_quar; i++)
        if (ordinal >= r->quar[i].from && ordinal <= r->quar[i].to)
            return 1;
    return 0;
}

/* ---------------- companion journal (GREG1) ---------------- */

/* Kind-specific field counts (fields after `when`, before impl). */
static int kind_field_count(const char *kind) {
    if (strcmp(kind, "dataset") == 0) return 10;
    if (strcmp(kind, "spend") == 0) return 10;
    if (strcmp(kind, "audit") == 0) return 21;
    if (strcmp(kind, "hold") == 0) return 3;
    if (strcmp(kind, "release") == 0) return 3;
    if (strcmp(kind, "quarantine") == 0) return 5;
    if (strcmp(kind, "publish") == 0) return 4;
    if (strcmp(kind, "access") == 0) return 3;
    return -1;
}

/* Split a line into fields by '|'. fields[] entries point into the
 * line buffer. Returns the count, or -1. */
static int split_into(char *line, char **fields, int maxf) {
    int n = 0;
    char *p = line;
    for (;;) {
        if (n >= maxf) return -1;
        fields[n++] = p;
        char *bar = strchr(p, '|');
        if (!bar) break;
        *bar = '\0';
        p = bar + 1;
    }
    return n;
}

/* Verify one companion line (hash, tag, seq, prev, kind shape). */
static int greg_verify_line(char *line, size_t len, uint64_t seq,
                            const char *prev, char out_hash[65]) {
    if (len < 66) return -1;
    if (line[len - 65] != '|') return -1;
    const char *hashfield = line + len - 64;
    for (int i = 0; i < 64; i++) {
        char ch = hashfield[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
            return -1;
    }
    char hex[MJ_SHA256_HEX];
    mj_sha256_hex(line, len - 65, hex);
    if (memcmp(hex, hashfield, 64) != 0) return -1;
    memcpy(out_hash, hashfield, 64);
    out_hash[64] = '\0';
    char *copy = (char *)malloc(len - 65 + 1);
    if (!copy) return -1;
    memcpy(copy, line, len - 65);
    copy[len - 65] = '\0';
    int cap = 48;
    char **fields = (char **)malloc((size_t)cap * sizeof(char *));
    if (!fields) {
        free(copy);
        return -1;
    }
    int nf = split_into(copy, fields, cap);
    int ok = 0;
    if (nf >= 10 && strcmp(fields[0], "GREG1") == 0) {
        char seqbuf[24];
        snprintf(seqbuf, sizeof seqbuf, "%llu",
                 (unsigned long long)seq);
        int kf = kind_field_count(fields[5]);
        /* nf counts the covered fields: 9 fixed + kind fields. */
        ok = kf >= 0 && nf == 9 + kf
             && strcmp(fields[1], seqbuf) == 0
             && strcmp(fields[2], prev) == 0;
    }
    free(fields);
    free(copy);
    return ok ? 0 : -1;
}

int gen_registry_verify_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char prev[65];
    memcpy(prev, GREG_ZERO_HASH, 65);
    uint64_t seq = 1;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    int rc = 0;
    while ((len = getline(&line, &cap, f)) > 0) {
        if (len > 0 && line[len - 1] == '\n') line[--len] = '\0';
        char h[65];
        if (greg_verify_line(line, (size_t)len, seq, prev, h) != 0) {
            rc = -1;
            break;
        }
        memcpy(prev, h, 65);
        seq++;
    }
    free(line);
    fclose(f);
    return rc;
}

/* Apply one parsed companion record to the registry state. fields
 * are the covered fields (hash excluded); nf == 9 + kind fields. */
static void greg_apply(gen_registry *r, char **f, int nf,
                       unsigned long long seq) {
    (void)nf;
    const char *kind = f[5];
    if (strcmp(kind, "dataset") == 0) {
        const char *event = f[7];
        if (strcmp(event, "register") == 0) {
            if (r->n_ds == r->cap_ds) {
                size_t nc = r->cap_ds ? r->cap_ds * 2 : 8;
                ds_entry *nd = (ds_entry *)realloc(
                    r->ds, nc * sizeof(ds_entry));
                if (!nd) return;
                r->ds = nd;
                r->cap_ds = nc;
            }
            ds_entry *e = &r->ds[r->n_ds];
            memset(e, 0, sizeof(*e));
            snprintf(e->info.id, sizeof e->info.id, "%s", f[8]);
            if (strcmp(f[9], "TRAIN") == 0) e->info.role = GEN_DS_TRAIN;
            else if (strcmp(f[9], "ACCEPT") == 0)
                e->info.role = GEN_DS_ACCEPT;
            else if (strcmp(f[9], "AUDIT") == 0)
                e->info.role = GEN_DS_AUDIT;
            else e->info.role = GEN_DS_DEVELOPMENT;
            int st = status_of(f[10]);
            e->info.status = st < 0 ? GEN_DS_ACTIVE : st;
            snprintf(e->info.content_hash,
                     sizeof e->info.content_hash, "%s", f[11]);
            snprintf(e->info.exset_hash, sizeof e->info.exset_hash,
                     "%s", f[12]);
            e->info.n = (size_t)strtoull(f[13], NULL, 10);
            e->info.budget = strtol(f[14], NULL, 10);
            e->info.s_estimate = -1.0;
            /* detail carries "source;provenance" */
            {
                const char *semi = strchr(f[16], ';');
                if (semi) {
                    size_t sl = (size_t)(semi - f[16]);
                    if (sl >= sizeof e->info.source)
                        sl = sizeof e->info.source - 1;
                    memcpy(e->info.source, f[16], sl);
                    e->info.source[sl] = '\0';
                    snprintf(e->info.provenance,
                             sizeof e->info.provenance, "%s",
                             semi + 1);
                } else {
                    snprintf(e->info.source, sizeof e->info.source,
                             "%s", f[16]);
                }
            }
            /* per-example hashes from the CSV field */
            if (e->info.n > 0 && strcmp(f[15], "-") != 0) {
                e->ex_hashes = (char (*)[65])malloc(
                    e->info.n * sizeof(char[65]));
                if (e->ex_hashes) {
                    size_t idx = 0;
                    const char *p = f[15];
                    while (*p && idx < e->info.n) {
                        memcpy(e->ex_hashes[idx], p, 64);
                        e->ex_hashes[idx][64] = '\0';
                        idx++;
                        p += 64;
                        if (*p == ',') p++;
                    }
                }
            }
            e->reg_seq = seq;
            r->n_ds++;
        } else {
            ds_entry *e = find_ds(r, f[8]);
            if (e) {
                int st = status_of(f[10]);
                if (st >= 0) e->info.status = st;
                if (strcmp(event, "milestone-50") == 0) {
                    e->milestone_stage = 1;
                    r->milestone_pending = 1;
                } else if (strcmp(event, "milestone-80") == 0) {
                    e->milestone_stage = 2;
                    r->milestone_pending = 1;
                }
            }
        }
    } else if (strcmp(kind, "spend") == 0) {
        ds_entry *e = find_ds(r, f[8]);
        long q_after = strtol(f[11], NULL, 10);
        long ordinal = strtol(f[12], NULL, 10);
        if (e) {
            e->info.queries_used = q_after;
            e->info.access_count++;
            if (strcmp(f[16], "-") != 0)
                e->info.s_estimate = strtod(f[16], NULL);
        }
        r->queries_since_audit++;
        if (strcmp(f[13], "accepted") == 0) {
            r->acceptances_since_audit++;
            if (ordinal > r->acceptance_ordinal)
                r->acceptance_ordinal = ordinal;
        }
        if (r->n_spends == r->cap_spends) {
            size_t nc = r->cap_spends ? r->cap_spends * 2 : 16;
            spend_entry *nd = (spend_entry *)realloc(
                r->spends, nc * sizeof(spend_entry));
            if (!nd) return;
            r->spends = nd;
            r->cap_spends = nc;
        }
        spend_entry *sp = &r->spends[r->n_spends++];
        memset(sp, 0, sizeof(*sp));
        sp->greg_seq = seq;
        sp->gjn_seq = strtoull(f[3], NULL, 10);
        snprintf(sp->gjn_hash, sizeof sp->gjn_hash, "%s", f[4]);
        snprintf(sp->ds_id, sizeof sp->ds_id, "%s", f[8]);
        sp->ordinal = ordinal;
        snprintf(sp->outcome, sizeof sp->outcome, "%s", f[13]);
        snprintf(sp->candidate, sizeof sp->candidate, "%s", f[14]);
    } else if (strcmp(kind, "audit") == 0) {
        ds_entry *a = find_ds(r, f[9]);
        ds_entry *u = find_ds(r, f[11]);
        if (a) a->info.access_count++;
        if (u) {
            u->info.audits_used++;
            u->info.access_count++;
        }
        snprintf(r->audit_base_digest, sizeof r->audit_base_digest,
                 "%s", f[14]);
        r->last_audit_seq = seq;
        r->queries_since_audit = 0;
        r->acceptances_since_audit = 0;
        r->milestone_pending = 0;
        if (strcmp(f[26], "PASS") == 0) {
            snprintf(r->last_pass_digest, sizeof r->last_pass_digest,
                     "%s", f[14]);
            r->prev_warn = 0;
            r->interval_divisor = 1;
        } else if (strcmp(f[26], "WARN") == 0) {
            r->prev_warn = 1;
            r->prev_G = strtod(f[19], NULL);
            r->interval_divisor = 2;
        } else if (strcmp(f[26], "FREEZE") == 0
                   || strcmp(f[26], "ESCALATE") == 0) {
            r->hold = 1;
            snprintf(r->hold_cause, sizeof r->hold_cause,
                     "audit-%s",
                     strcmp(f[26], "FREEZE") == 0 ? "freeze"
                                                  : "escalate");
        }
    } else if (strcmp(kind, "hold") == 0) {
        r->hold = 1;
        snprintf(r->hold_cause, sizeof r->hold_cause, "%s", f[8]);
    } else if (strcmp(kind, "release") == 0) {
        r->hold = 0;
        r->hold_cause[0] = '\0';
    } else if (strcmp(kind, "quarantine") == 0) {
        if (r->n_quar < 32) {
            r->quar[r->n_quar].from = strtol(f[8], NULL, 10);
            r->quar[r->n_quar].to = strtol(f[9], NULL, 10);
            r->n_quar++;
        }
    } else if (strcmp(kind, "publish") == 0) {
        if (r->n_pubs == r->cap_pubs) {
            size_t nc = r->cap_pubs ? r->cap_pubs * 2 : 8;
            publish_entry *nd = (publish_entry *)realloc(
                r->pubs, nc * sizeof(publish_entry));
            if (!nd) return;
            r->pubs = nd;
            r->cap_pubs = nc;
        }
        publish_entry *pe = &r->pubs[r->n_pubs++];
        memset(pe, 0, sizeof(*pe));
        snprintf(pe->digest, sizeof pe->digest, "%s", f[7]);
        pe->granted = strcmp(f[8], "granted") == 0;
        pe->ordinal = strtol(f[9], NULL, 10);
    } else if (strcmp(kind, "access") == 0) {
        ds_entry *e = find_ds(r, f[7]);
        if (e) e->info.access_count++;
    }
}

/* Verify the chain and replay every record into r. */
static int greg_replay(gen_registry *r, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char prev[65];
    memcpy(prev, GREG_ZERO_HASH, 65);
    uint64_t seq = 1;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    int rc = 0;
    while ((len = getline(&line, &cap, f)) > 0) {
        if (len > 0 && line[len - 1] == '\n') line[--len] = '\0';
        char h[65];
        if (greg_verify_line(line, (size_t)len, seq, prev, h) != 0) {
            rc = -1;
            break;
        }
        /* parse the covered bytes and apply */
        char *copy = (char *)malloc((size_t)len - 65 + 1);
        if (!copy) {
            rc = -1;
            break;
        }
        memcpy(copy, line, (size_t)len - 65);
        copy[len - 65] = '\0';
        int fcap = 48;
        char **fields = (char **)malloc((size_t)fcap * sizeof(char *));
        if (!fields) {
            free(copy);
            rc = -1;
            break;
        }
        int nf = split_into(copy, fields, fcap);
        if (nf >= 10) greg_apply(r, fields, nf, seq);
        free(fields);
        free(copy);
        memcpy(prev, h, 65);
        seq++;
    }
    free(line);
    fclose(f);
    if (rc == 0) {
        memcpy(r->head, prev, 65);
        r->count = (size_t)(seq - 1);
    }
    return rc;
}

/* Append one record. kindfields is the '|'-joined kind-specific
 * field string; pver is the acceptance-policy version. The record
 * is applied to the live state before returning, so callers update
 * their bookkeeping through the same path replay uses. */
static int greg_append(gen_registry *r, const char *kind,
                       unsigned long long gjn_seq,
                       const char *gjn_hash, const char *kindfields,
                       const char *pver) {
    if (!field_ok(kind) || !field_ok(pver) || !field_ok(gjn_hash))
        return -1;
    /* kindfields is '|'-joined by construction; its components are
     * field-checked by the builders. It must still be one line. */
    for (const char *p = kindfields; *p; p++)
        if (*p == '\n' || *p == '\r') return -1;
    char when[21];
    now_utc(when);
    size_t need = strlen(kindfields) + strlen(kind) + strlen(pver)
                  + strlen(gjn_hash) + 256;
    char *body = (char *)malloc(need);
    if (!body) return -1;
    int n = snprintf(body, need,
                     "GREG1|%llu|%s|%llu|%s|%s|%s|%s|%s|%s",
                     (unsigned long long)(r->count + 1), r->head,
                     gjn_seq, gjn_hash, kind, when, kindfields,
                     GEN_AUDIT_IMPL_VERSION, pver);
    if (n < 0 || (size_t)n >= need) {
        free(body);
        return -1;
    }
    char hex[MJ_SHA256_HEX];
    mj_sha256_hex(body, (size_t)n, hex);
    FILE *f = fopen(r->path, "ab");
    if (!f) {
        free(body);
        return -1;
    }
    int rc = -1;
    if (fprintf(f, "%s|%s\n", body, hex) >= 0 && fclose(f) == 0) {
        memcpy(r->head, hex, 65);
        r->count++;
        rc = 0;
        f = NULL;
    }
    if (f) fclose(f);
    if (rc == 0) {
        /* apply to live state through the replay path */
        char *copy = xstrdup(body);
        if (copy) {
            int fcap = 48;
            char **fields =
                (char **)malloc((size_t)fcap * sizeof(char *));
            if (fields) {
                int nf = split_into(copy, fields, fcap);
                if (nf >= 10)
                    greg_apply(r, fields, nf,
                               (unsigned long long)r->count);
                free(fields);
            }
            free(copy);
        }
    }
    free(body);
    return rc;
}

/* The GJN1 cross-link for a record that belongs to the journal's
 * current head (records written between transactions). */
static void gjn_link(const gen_registry *r,
                     unsigned long long *seq_out, char hash_out[65]) {
    if (r->gjn) {
        *seq_out = (unsigned long long)gen_journal_count(r->gjn);
        gen_journal_head(r->gjn, hash_out);
    } else {
        *seq_out = 0;
        snprintf(hash_out, 65, "-");
    }
}

/* ---------------- registry open/close and queries ---------------- */

static void registry_init_state(gen_registry *r) {
    memcpy(r->head, GREG_ZERO_HASH, 65);
    r->count = 0;
    r->interval_divisor = 1;
    r->prev_G = 0.0;
    snprintf(r->audit_base_digest, sizeof r->audit_base_digest, "-");
    snprintf(r->last_pass_digest, sizeof r->last_pass_digest, "-");
}

gen_registry *gen_registry_open(const char *greg_path,
                                gen_journal *gjn) {
    FILE *f = fopen(greg_path, "ab");
    if (!f) return NULL;
    fclose(f);
    gen_registry *r = (gen_registry *)calloc(1, sizeof(*r));
    if (!r) return NULL;
    registry_init_state(r);
    r->path = xstrdup(greg_path);
    if (!r->path) {
        free(r);
        return NULL;
    }
    r->gjn = gjn;
    if (greg_replay(r, greg_path) != 0) {
        gen_registry_close(r);
        return NULL;
    }
    return r;
}

void gen_registry_close(gen_registry *r) {
    if (!r) return;
    for (size_t i = 0; i < r->n_ds; i++) free(r->ds[i].ex_hashes);
    free(r->ds);
    free(r->spends);
    free(r->pubs);
    free(r->path);
    free(r);
}

int gen_registry_dataset_info(const gen_registry *r, const char *id,
                              gen_dataset_info *info) {
    const ds_entry *e = find_ds_c(r, id);
    if (!e) return -1;
    *info = e->info;
    return 0;
}

size_t gen_registry_dataset_count(const gen_registry *r) {
    return r->n_ds;
}

int gen_registry_check_disjoint(const gen_registry *r) {
    for (size_t i = 0; i < r->n_ds; i++) {
        if (r->ds[i].info.status != GEN_DS_ACTIVE) continue;
        for (size_t j = i + 1; j < r->n_ds; j++) {
            if (r->ds[j].info.status != GEN_DS_ACTIVE) continue;
            if (r->ds[i].ex_hashes && r->ds[j].ex_hashes
                && hashes_intersect(r->ds[i].ex_hashes,
                                    r->ds[i].info.n,
                                    r->ds[j].ex_hashes,
                                    r->ds[j].info.n))
                return -1;
        }
    }
    return 0;
}

int gen_registry_verify_accounting(const gen_registry *r) {
    gen_registry *t = (gen_registry *)calloc(1, sizeof(*t));
    if (!t) return -1;
    registry_init_state(t);
    int rc = greg_replay(t, r->path);
    if (rc == 0) {
        if (t->n_ds != r->n_ds) rc = -1;
        for (size_t i = 0; rc == 0 && i < r->n_ds; i++) {
            const ds_entry *a = &r->ds[i];
            const ds_entry *b = find_ds_c(t, a->info.id);
            if (!b || b->info.queries_used != a->info.queries_used
                || b->info.audits_used != a->info.audits_used
                || b->info.access_count != a->info.access_count
                || b->info.status != a->info.status)
                rc = -1;
        }
        if (t->acceptance_ordinal != r->acceptance_ordinal
            || t->hold != r->hold)
            rc = -1;
    }
    gen_registry_close(t);
    return rc;
}

int gen_registry_acceptance_covered(const gen_registry *r,
                                    unsigned long long gjn_seq,
                                    const char *gjn_hash) {
    for (size_t i = 0; i < r->n_spends; i++) {
        const spend_entry *sp = &r->spends[i];
        if (sp->gjn_seq != gjn_seq
            || strcmp(sp->gjn_hash, gjn_hash) != 0)
            continue;
        const ds_entry *e = find_ds_c(r, sp->ds_id);
        if (e && e->reg_seq < sp->greg_seq
            && e->info.role == GEN_DS_ACCEPT)
            return 1;
    }
    return 0;
}

/* ---------------- registration and status transitions ---------- */

int gen_registry_register(gen_registry *r, const char *id, int role,
                          const gen_example *ex, size_t n,
                          const char *source, const char *provenance,
                          long budget) {
    if (!r || !id || !ex || n == 0 || !source || !provenance)
        return -1;
    if (role < GEN_DS_TRAIN || role > GEN_DS_DEVELOPMENT) return -1;
    if (!field_ok(id) || !field_ok(source) || !field_ok(provenance))
        return -1;
    if (find_ds(r, id)) return -1; /* ids are identities */
    char (*hashes)[65] = sorted_example_hashes(ex, n);
    if (!hashes) return -1;
    /* pairwise disjointness against every ACTIVE registration */
    for (size_t i = 0; i < r->n_ds; i++) {
        if (r->ds[i].info.status != GEN_DS_ACTIVE) continue;
        if (r->ds[i].ex_hashes
            && hashes_intersect(hashes, n, r->ds[i].ex_hashes,
                                r->ds[i].info.n)) {
            free(hashes);
            return -1;
        }
    }
    char content[65], exset[65];
    gen_examples_content_hash(ex, n, content);
    exset_hash_of(hashes, n, exset);
    /* kind fields: event|id|role|status|content|exset|n|budget|
     * ex_hashes_csv|source;provenance */
    size_t csv_len = n * 65 + 1;
    char *csv = (char *)malloc(csv_len);
    if (!csv) {
        free(hashes);
        return -1;
    }
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
        if (i) csv[off++] = ',';
        memcpy(csv + off, hashes[i], 64);
        off += 64;
    }
    csv[off] = '\0';
    free(hashes);
    size_t klen = strlen(id) + strlen(source) + strlen(provenance)
                  + csv_len + 256;
    char *kf = (char *)malloc(klen);
    if (!kf) {
        free(csv);
        return -1;
    }
    snprintf(kf, klen, "register|%s|%s|active|%s|%s|%llu|%ld|%s|%s;%s",
             id, role_name(role), content, exset,
             (unsigned long long)n, budget, csv, source, provenance);
    free(csv);
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    int rc = greg_append(r, "dataset", ls, lh, kf,
                         GEN_AUDIT_POLICY_VERSION);
    free(kf);
    return rc;
}

int gen_registry_register_dataset(gen_registry *r, const char *id,
                                  int role, const gen_dataset *ds,
                                  const char *source,
                                  const char *provenance, long budget) {
    if (!ds) return -1;
    return gen_registry_register(r, id, role, ds->ex, ds->n, source,
                                 provenance, budget);
}

/* Append a dataset status-event record (retire / burn / exhausted /
 * milestone). The record's status field carries the status AFTER
 * the event; milestones keep the current status. */
static int dataset_event(gen_registry *r, const ds_entry *e,
                         const char *event, int status_after,
                         const char *cause) {
    char kf[1024];
    snprintf(kf, sizeof kf, "%s|%s|%s|%s|%s|%s|%llu|%ld|-|%s",
             event, e->info.id, role_name(e->info.role),
             status_name(status_after), e->info.content_hash,
             e->info.exset_hash, (unsigned long long)e->info.n,
             e->info.budget, cause);
    if (!field_ok(cause)) return -1;
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    return greg_append(r, "dataset", ls, lh, kf,
                       GEN_AUDIT_POLICY_VERSION);
}

static int append_hold(gen_registry *r, const char *lineage,
                       const char *cause, const char *detail,
                       const char *pver) {
    char kf[1024];
    if (!field_ok(lineage) || !field_ok(cause) || !field_ok(detail))
        return -1;
    snprintf(kf, sizeof kf, "%s|%s|%s", lineage, cause, detail);
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    return greg_append(r, "hold", ls, lh, kf, pver);
}

int gen_registry_retire(gen_registry *r, const char *id,
                        const char *cause) {
    ds_entry *e = find_ds(r, id);
    if (!e || !cause) return -1;
    return dataset_event(r, e, "retire", GEN_DS_RETIRED, cause);
}

int gen_registry_burn(gen_registry *r, const char *id,
                      const char *cause) {
    ds_entry *e = find_ds(r, id);
    if (!e || !cause) return -1;
    int role = e->info.role;
    if (dataset_event(r, e, "burn", GEN_DS_BURNED, cause) != 0)
        return -1;
    if (role == GEN_DS_AUDIT) {
        /* S7.1: audits since contamination could have begun are
         * void; the lineage freezes pending review. */
        return append_hold(r, "-", "audit-set-burned", cause,
                           GEN_AUDIT_POLICY_VERSION);
    }
    return 0;
}

int gen_registry_record_access(gen_registry *r, const char *id,
                               int access_kind, const char *detail) {
    ds_entry *e = find_ds(r, id);
    if (!e || !detail || !field_ok(detail)) return -1;
    if (access_kind < GEN_ACCESS_QUERY
        || access_kind > GEN_ACCESS_INDIRECT_INFLUENCE)
        return -1;
    char kf[1024];
    snprintf(kf, sizeof kf, "%s|%s|%s", id, access_name(access_kind),
             detail);
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    if (greg_append(r, "access", ls, lh, kf,
                    GEN_AUDIT_POLICY_VERSION) != 0)
        return -1;
    if (access_kind == GEN_ACCESS_INDIRECT_INFLUENCE
        && e->info.role == GEN_DS_AUDIT
        && e->info.status == GEN_DS_ACTIVE) {
        /* S7.1: an AUDIT set shown to have influenced a decision is
         * burned, and the lineage freezes pending review. */
        return gen_registry_burn(r, id,
                                 "indirect-influence-access");
    }
    return 0;
}

/* ---------------- the audited learn() ---------------- */

const char *gen_protocol_audit_due(const gen_registry *r,
                                   const gen_audit_policy *ap) {
    if (!ap) return NULL;
    if (r->milestone_pending) return "budget-milestone";
    long na = ap->n_acc > 0 ? ap->n_acc : 1;
    long eff = na / (r->interval_divisor > 0 ? r->interval_divisor
                                             : 1);
    if (eff < 1) eff = 1;
    if (r->acceptances_since_audit >= eff)
        return "acceptance-interval";
    if (ap->q_max > 0 && r->queries_since_audit >= ap->q_max)
        return "query-interval";
    return NULL;
}

/* Per-example losses of a model on a dataset, through the public
 * forward (the same objective learn() evaluates). Caller frees. */
static float *losses_on(const gen_model *m, const gen_config *cfg,
                        const gen_dataset *ds) {
    float *out = (float *)malloc(ds->n * sizeof(float));
    if (!out) return NULL;
    gen_forward_result fr;
    for (size_t i = 0; i < ds->n; i++) {
        gen_forward(m, cfg, &ds->ex[i], &fr, NULL, NULL, NULL);
        out[i] = fr.loss;
    }
    return out;
}

/* Journal a protocol admission abort into GJN1, in exactly the
 * shape gen_learn.c's own aborts take. */
static void protocol_abort(gen_registry *r, const gen_policy *policy,
                           const gen_model *live,
                           const gen_example *train_batch,
                           size_t n_train, const char *txn_id,
                           const char *cause, gen_learn_result *res) {
    memset(res, 0, sizeof(*res));
    res->loss_val_start = -1.0f;
    res->loss_post = -1.0f;
    res->final_state = GEN_LS_ABORTED;
    res->abort_state = GEN_LS_POLICY_VERIFIED; /* S2 */
    gen_model_digest(live, -1, res->start_digest);
    if (!r->gjn) return;
    char when[21];
    now_utc(when);
    char bdig[96];
    batch_digest_str(train_batch, n_train, "actual", bdig);
    char notes[512];
    snprintf(notes, sizeof notes, "aborted at state S%d; cause %s",
             GEN_LS_POLICY_VERIFIED, cause);
    gen_journal_record rec;
    rec.txn = txn_id ? txn_id : "-";
    rec.when = when;
    rec.kind = "learn";
    rec.policy = (policy && policy->policy_id) ? policy->policy_id
                                              : "-";
    rec.grader = "acceptance-rule";
    rec.batch = bdig;
    rec.start = res->start_digest;
    rec.candidate = "-";
    rec.update = "-";
    rec.loss_pre = "-";
    rec.loss_post = "-";
    rec.shift = "-";
    rec.gates = "-";
    rec.outcome = "aborted";
    rec.notes = notes;
    gen_journal_append(r->gjn, &rec);
}

int gen_learn_audited(gen_registry *r, const gen_audit_policy *ap,
                      gen_model *live, const gen_config *cfg,
                      const gen_policy *policy,
                      const gen_example *train_batch, size_t n_train,
                      const gen_dataset *accept_ds,
                      const char *txn_id, gen_learn_result *res) {
    if (!r || !ap || !live || !cfg || !policy || !train_batch
        || !accept_ds || !res)
        return -1;
    const char *pver = ap->policy_version ? ap->policy_version
                                         : GEN_AUDIT_POLICY_VERSION;
    ds_entry *A = find_ds(r, ap->accept_id);
    ds_entry *U = find_ds(r, ap->audit_id);
    ds_entry *T = find_ds(r, ap->train_id);
    const char *cause = NULL;
    if (!A)
        cause = "acceptance-set-invalid";
    else if (A->info.role != GEN_DS_ACCEPT)
        cause = "acceptance-set-ineligible";
    else if (A->info.status == GEN_DS_EXHAUSTED
             || (A->info.budget >= 0
                 && A->info.queries_used >= A->info.budget))
        cause = "acceptance-set-exhausted";
    else if (A->info.status == GEN_DS_RETIRED)
        cause = "acceptance-set-retired";
    else if (A->info.status == GEN_DS_BURNED)
        cause = "acceptance-set-burned";
    else if (A->info.status != GEN_DS_ACTIVE)
        cause = "acceptance-set-invalid";
    if (!cause && r->hold) cause = "audit-hold";
    if (!cause && gen_protocol_audit_due(r, ap)) {
        int u_ok = U && U->info.role == GEN_DS_AUDIT
                   && U->info.status == GEN_DS_ACTIVE;
        if (!u_ok) {
            /* S7.2 fail-closed: an audit is due and cannot run.
             * The hold is set now; this attempt names the root
             * cause, later attempts name the hold. */
            append_hold(r, ap->lineage_id ? ap->lineage_id : "-",
                        "audit-set-invalid",
                        "audit due with no valid audit set; "
                        "fail-closed (S7.2)",
                        pver);
            cause = "audit-set-invalid";
        } else {
            cause = "audit-due";
        }
    }
    if (!cause) {
        if (!U)
            cause = "audit-set-invalid";
        else if (U->info.role != GEN_DS_AUDIT)
            cause = "audit-set-ineligible";
        else if (U->info.status != GEN_DS_ACTIVE)
            cause = "audit-set-invalid";
    }
    if (!cause) {
        if (!T)
            cause = "training-set-invalid";
        else if (T->info.role != GEN_DS_TRAIN)
            cause = "training-set-ineligible";
        else if (T->info.status != GEN_DS_ACTIVE)
            cause = "training-set-invalid";
    }
    if (!cause) {
        char h[65];
        gen_examples_content_hash(train_batch, n_train, h);
        if (strcmp(h, T->info.content_hash) != 0) {
            cause = "training-set-mismatch";
        } else {
            gen_dataset_content_hash(accept_ds, h);
            if (strcmp(h, A->info.content_hash) != 0)
                cause = "acceptance-set-mismatch";
        }
    }
    if (cause) {
        protocol_abort(r, policy, live, train_batch, n_train, txn_id,
                       cause, res);
        return 0;
    }

    /* First-use s estimation (S2.1): the start state's per-example
     * losses on A, differenced against the accepted candidate's at
     * the spend below. */
    int want_s = A->info.s_estimate < 0;
    float *pre_losses = want_s ? losses_on(live, cfg, accept_ds)
                               : NULL;

    int rc = gen_learn(live, cfg, policy, train_batch, n_train,
                       accept_ds->ex, accept_ds->n, r->gjn, txn_id,
                       res);
    if (rc != 0) {
        free(pre_losses);
        return rc;
    }

    if (res->loss_post != -1.0f) {
        /* S9 was evaluated: one query, journaled (S3.1). Rolled-back
         * and S9-aborted transactions spend exactly as accepted
         * ones do; selection acts on evaluated candidates. */
        long q_before = A->info.queries_used;
        long ordinal = -1;
        if (res->final_state == GEN_LS_ACCEPTED)
            ordinal = r->acceptance_ordinal + 1;
        const char *outcome =
            res->final_state == GEN_LS_ACCEPTED    ? "accepted"
            : res->final_state == GEN_LS_ROLLED_BACK ? "rolled-back"
                                                     : "aborted";
        char sest[32];
        snprintf(sest, sizeof sest, "-");
        if (want_s && pre_losses
            && res->final_state == GEN_LS_ACCEPTED
            && accept_ds->n > 1) {
            float *post = losses_on(live, cfg, accept_ds);
            if (post) {
                double mean = 0.0;
                for (size_t i = 0; i < accept_ds->n; i++)
                    mean += (double)post[i] - pre_losses[i];
                mean /= (double)accept_ds->n;
                double var = 0.0;
                for (size_t i = 0; i < accept_ds->n; i++) {
                    double d = (double)post[i] - pre_losses[i] - mean;
                    var += d * d;
                }
                var /= (double)(accept_ds->n - 1);
                snprintf(sest, sizeof sest, "%.6f", sqrt(var));
                free(post);
            }
        }
        char aref[320];
        if (U)
            snprintf(aref, sizeof aref, "%s:%s:%llu", U->info.id,
                     U->info.content_hash,
                     (unsigned long long)r->last_audit_seq);
        else
            snprintf(aref, sizeof aref, "-");
        char cand[65];
        snprintf(cand, sizeof cand, "%s",
                 res->candidate_digest[0] ? res->candidate_digest
                                          : "-");
        char kf[1024];
        snprintf(kf, sizeof kf, "%s|%s|%s|%ld|%ld|%ld|%s|%s|%s|%s",
                 ap->lineage_id ? ap->lineage_id : "-",
                 A->info.id, A->info.content_hash, q_before,
                 q_before + 1, ordinal, outcome, cand, aref, sest);
        unsigned long long ls;
        char lh[65];
        gjn_link(r, &ls, lh); /* the learn record just appended */
        greg_append(r, "spend", ls, lh, kf, pver);
        /* Milestones and exhaustion (S3.2), from the updated state. */
        ds_entry *A2 = find_ds(r, ap->accept_id);
        if (A2 && A2->info.budget > 0) {
            long b = A2->info.budget, q = A2->info.queries_used;
            if (A2->milestone_stage < 1 && q * 2 >= b)
                dataset_event(r, A2, "milestone-50",
                              A2->info.status, "budget-milestone-50");
            if (A2->milestone_stage < 2 && q * 5 >= b * 4)
                dataset_event(r, A2, "milestone-80",
                              A2->info.status, "budget-milestone-80");
            if (q >= b && A2->info.status == GEN_DS_ACTIVE)
                dataset_event(r, A2, "exhausted", GEN_DS_EXHAUSTED,
                              "acceptance-budget-exhausted");
        }
    }
    free(pre_losses);
    return rc;
}

/* ---------------- the audit ---------------- */

static double mean_f(const float *v, size_t n) {
    double s = 0.0;
    for (size_t i = 0; i < n; i++) s += v[i];
    return n ? s / (double)n : 0.0;
}

/* Variance of the per-example differences (a - b). */
static double var_diff(const float *a, const float *b, size_t n) {
    if (n < 2) return 0.0;
    double mean = 0.0;
    for (size_t i = 0; i < n; i++) mean += (double)a[i] - b[i];
    mean /= (double)n;
    double var = 0.0;
    for (size_t i = 0; i < n; i++) {
        double d = (double)a[i] - b[i] - mean;
        var += d * d;
    }
    return var / (double)(n - 1);
}

int gen_audit_run(gen_registry *r, const gen_audit_policy *ap,
                  const gen_model *theta_base,
                  const gen_model *theta_now, const gen_config *cfg,
                  const gen_dataset *accept_ds,
                  const gen_dataset *audit_ds,
                  const gen_dataset *probe_ds, const char *trigger,
                  gen_audit_result *out) {
    if (!r || !ap || !theta_base || !theta_now || !cfg || !accept_ds
        || !audit_ds || !probe_ds || !trigger || !out)
        return -1;
    if (!field_ok(trigger)) return -1;
    const char *pver = ap->policy_version ? ap->policy_version
                                         : GEN_AUDIT_POLICY_VERSION;
    ds_entry *A = find_ds(r, ap->accept_id);
    ds_entry *U = find_ds(r, ap->audit_id);
    int u_ok = U && U->info.role == GEN_DS_AUDIT
               && U->info.status == GEN_DS_ACTIVE;
    if (!A || A->info.role != GEN_DS_ACCEPT || !u_ok) {
        if (!u_ok && !r->hold)
            append_hold(r, ap->lineage_id ? ap->lineage_id : "-",
                        "audit-set-invalid",
                        "audit due with no valid audit set; "
                        "fail-closed (S7.2)",
                        pver);
        return -1;
    }
    char h[65];
    gen_dataset_content_hash(accept_ds, h);
    if (strcmp(h, A->info.content_hash) != 0) return -1;
    gen_dataset_content_hash(audit_ds, h);
    if (strcmp(h, U->info.content_hash) != 0) return -1;

    float *bA = losses_on(theta_base, cfg, accept_ds);
    float *nA = losses_on(theta_now, cfg, accept_ds);
    float *bU = losses_on(theta_base, cfg, audit_ds);
    float *nU = losses_on(theta_now, cfg, audit_ds);
    float *bP = losses_on(theta_base, cfg, probe_ds);
    float *nP = losses_on(theta_now, cfg, probe_ds);
    if (!bA || !nA || !bU || !nU || !bP || !nP) {
        free(bA); free(nA); free(bU); free(nU); free(bP); free(nP);
        return -1;
    }
    size_t na = accept_ds->n, nu = audit_ds->n, np = probe_ds->n;
    double dA = mean_f(nA, na) - mean_f(bA, na);
    double dU = mean_f(nU, nu) - mean_f(bU, nu);
    double dP = mean_f(nP, np) - mean_f(bP, np);
    double varA = var_diff(nA, bA, na);
    double varU = var_diff(nU, bU, nu);
    double varP = var_diff(nP, bP, np);
    free(bA); free(nA); free(bU); free(nU); free(bP); free(nP);

    double G = dU - dA;
    double se_g = sqrt(varA / (double)na + varU / (double)nu);
    double se_u = sqrt(varU / (double)nu);
    double z_g = se_g > 0.0 ? G / se_g
                            : (G > 0.0 ? 1e9 : (G < 0.0 ? -1e9 : 0.0));
    double z_u = se_u > 0.0 ? dU / se_u
                            : (dU < 0.0 ? -1e9 : (dU > 0.0 ? 1e9 : 0.0));
    double se_diff = sqrt(varU / (double)nu + varP / (double)np);
    int probe_ok = se_diff > 0.0 ? fabs(dU - dP) <= 3.0 * se_diff
                                 : (dU == dP);
    int low_power = se_g > ap->delta_min ? 1 : 0;
    int verdict;
    if (!probe_ok)
        verdict = GEN_AUDIT_ESCALATE;
    else
        verdict = gen_audit_verdict_fn(
            G, z_g, dU, z_u, ap->delta_min,
            (r->prev_warn && G > r->prev_G) ? 1 : 0);

    char base_d[65], now_d[65];
    gen_model_digest(theta_base, -1, base_d);
    gen_model_digest(theta_now, -1, now_d);
    int hold_after = r->hold || verdict == GEN_AUDIT_FREEZE
                     || verdict == GEN_AUDIT_ESCALATE;
    char kf[2048];
    snprintf(kf, sizeof kf,
             "%s|%s|%s|%s|%s|%s|%s|%s|%llu|%llu|%.6f|%.6f|%.6f|%.6g|"
             "%.6f|%.6f|%.6f|%s|%s|%s|%s",
             ap->lineage_id ? ap->lineage_id : "-", trigger,
             A->info.id, A->info.content_hash, U->info.id,
             U->info.content_hash, base_d, now_d,
             (unsigned long long)na, (unsigned long long)nu, dA, dU,
             G, se_g, z_g, z_u, dP, probe_ok ? "ok" : "suspect",
             low_power ? "low-power" : "-", verdict_name(verdict),
             hold_after ? "held" : "clear");
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    if (greg_append(r, "audit", ls, lh, kf, pver) != 0) return -1;
    /* The AUDIT set's own budget (S3.5): spent audits retire it. */
    ds_entry *U2 = find_ds(r, ap->audit_id);
    if (U2 && U2->info.budget > 0
        && U2->info.audits_used >= U2->info.budget
        && U2->info.status == GEN_DS_ACTIVE)
        dataset_event(r, U2, "retire", GEN_DS_RETIRED,
                      "audit-budget-exhausted");

    out->dA = dA;
    out->dU = dU;
    out->G = G;
    out->se_g = se_g;
    out->z_g = z_g;
    out->z_u = z_u;
    out->dP = dP;
    out->probe_ok = probe_ok;
    out->low_power = low_power;
    out->verdict = verdict;
    return 0;
}

int gen_audit_satisfies_promotion(const gen_audit_result *res) {
    return res && res->verdict == GEN_AUDIT_PASS && !res->low_power;
}

/* ---------------- hold, release, quarantine ---------------- */

int gen_protocol_hold(const gen_registry *r) { return r->hold; }

int gen_protocol_release(gen_registry *r, const char *authority,
                         const char *detail) {
    if (!r || !authority || !detail || !field_ok(authority)
        || !field_ok(detail))
        return -1;
    if (!r->hold) return -1;
    char kf[1024];
    snprintf(kf, sizeof kf, "-|%s|%s", authority, detail);
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    return greg_append(r, "release", ls, lh, kf,
                       GEN_AUDIT_POLICY_VERSION);
}

int gen_protocol_quarantine(gen_registry *r, long seg_from,
                            long seg_to, const char *reverted_digest,
                            const char *decision) {
    if (!r || !reverted_digest || !decision || !field_ok(decision))
        return -1;
    if (seg_from < 1 || seg_to < seg_from
        || seg_to > r->acceptance_ordinal)
        return -1;
    if (strcmp(r->last_pass_digest, "-") == 0
        || strcmp(reverted_digest, r->last_pass_digest) != 0)
        return -1; /* the revert target is the last PASS state */
    char kf[1024];
    snprintf(kf, sizeof kf, "-|%ld|%ld|%s|%s", seg_from, seg_to,
             reverted_digest, decision);
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    return greg_append(r, "quarantine", ls, lh, kf,
                       GEN_AUDIT_POLICY_VERSION);
}

long gen_protocol_acceptance_ordinal(const gen_registry *r) {
    return r->acceptance_ordinal;
}

void gen_protocol_last_pass_digest(const gen_registry *r,
                                   char out[65]) {
    snprintf(out, 65, "%s", r->last_pass_digest);
}

void gen_protocol_audit_base_digest(const gen_registry *r,
                                    char out[65]) {
    snprintf(out, 65, "%s", r->audit_base_digest);
}

/* ---------------- the publication layer ---------------- */

static int checkpoint_param_digest(const char *path, char out[65]) {
    gen_model *m = gen_model_create();
    if (!m) return -1;
    size_t cap = 1u << 16;
    void *extra = malloc(cap);
    if (!extra) {
        gen_model_free(m);
        return -1;
    }
    size_t elen = 0;
    int rc = gen_checkpoint_load(m, extra, cap, &elen, path);
    if (rc == 0) gen_model_digest(m, -1, out);
    free(extra);
    gen_model_free(m);
    return rc;
}

static int append_publish(gen_registry *r, const char *digest,
                          const char *result, long ordinal,
                          const char *detail) {
    char kf[1024];
    if (!field_ok(detail)) return -1;
    snprintf(kf, sizeof kf, "%s|%s|%ld|%s", digest, result, ordinal,
             detail);
    unsigned long long ls;
    char lh[65];
    gjn_link(r, &ls, lh);
    return greg_append(r, "publish", ls, lh, kf,
                       GEN_AUDIT_POLICY_VERSION);
}

int gen_publish_checkpoint(gen_registry *r, const char *path) {
    if (!r || !path) return 1;
    char d[65];
    if (checkpoint_param_digest(path, d) != 0) {
        append_publish(r, "-", "refused", -1,
                       "checkpoint unreadable or malformed");
        return 1;
    }
    const spend_entry *found = NULL;
    for (size_t i = 0; i < r->n_spends; i++) {
        if (strcmp(r->spends[i].candidate, d) == 0
            && strcmp(r->spends[i].outcome, "accepted") == 0)
            found = &r->spends[i];
    }
    if (!found) {
        append_publish(r, d, "refused", -1,
                       "no accepted protocol transaction produced "
                       "this checkpoint; it remains research");
        return 1;
    }
    if (ordinal_quarantined(r, found->ordinal)) {
        append_publish(r, d, "refused", found->ordinal,
                       "producing acceptance is quarantined; "
                       "checkpoint is non-promotable");
        return 1;
    }
    append_publish(r, d, "granted", found->ordinal,
                   "candidate of an accepted protocol transaction");
    return 0;
}

int gen_checkpoint_kind(gen_registry *r, const char *path) {
    if (!r || !path) return GEN_CKPT_RESEARCH;
    char d[65];
    if (checkpoint_param_digest(path, d) != 0)
        return GEN_CKPT_RESEARCH;
    for (size_t i = 0; i < r->n_pubs; i++) {
        if (r->pubs[i].granted
            && strcmp(r->pubs[i].digest, d) == 0
            && !ordinal_quarantined(r, r->pubs[i].ordinal))
            return GEN_CKPT_PRODUCTION;
    }
    return GEN_CKPT_RESEARCH;
}

/* ---------------- journal classification (GZ-01) ---------------- */

static int parse_float_field(const char *s) {
    if (strcmp(s, "-") == 0) return 1;
    if (!*s) return 0;
    char *end = NULL;
    (void)strtod(s, &end);
    return end && *end == '\0';
}

int gen_journal_classify(const char *gjn_path, const char *greg_path,
                         gen_journal_class *out) {
    if (!gjn_path || !out) return -1;
    memset(out, 0, sizeof(*out));
    int gjn_ok = gen_journal_verify_file(gjn_path) == 0;
    int greg_ok = 1;
    if (greg_path) greg_ok = gen_registry_verify_file(greg_path) == 0;
    out->structural_valid = (gjn_ok && greg_ok) ? 1 : 0;
    if (!out->structural_valid) {
        snprintf(out->reason, sizeof out->reason,
                 "a journal chain does not verify; the record is "
                 "structurally invalid");
        return 0;
    }
    /* Historical validity: every record parses under its era's
     * vocabulary. Accepted records are collected for the
     * authorization pass. */
    FILE *f = fopen(gjn_path, "rb");
    if (!f) return -1;
    int hist = 1;
    unsigned long long acc_seq[512];
    char acc_hash[512][65];
    size_t n_acc = 0;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    while ((len = getline(&line, &cap, f)) > 0) {
        if (len > 0 && line[len - 1] == '\n') line[--len] = '\0';
        char *copy = xstrdup(line);
        if (!copy) {
            hist = 0;
            break;
        }
        int fcap = 24;
        char **fields =
            (char **)malloc((size_t)fcap * sizeof(char *));
        if (!fields) {
            free(copy);
            hist = 0;
            break;
        }
        int nf = split_into(copy, fields, fcap);
        if (nf != 19) {
            hist = 0;
        } else {
            const char *kind = fields[5];
            const char *outcome = fields[16];
            if (strcmp(kind, "ponder") != 0
                && strcmp(kind, "learn") != 0)
                hist = 0;
            if (strcmp(outcome, "accepted") != 0
                && strcmp(outcome, "rolled-back") != 0
                && strcmp(outcome, "aborted") != 0
                && strcmp(outcome, "ponder") != 0)
                hist = 0;
            if (!parse_float_field(fields[12])
                || !parse_float_field(fields[13])
                || !parse_float_field(fields[14]))
                hist = 0;
            if (hist && strcmp(kind, "learn") == 0
                && strcmp(outcome, "accepted") == 0) {
                if (n_acc < 512) {
                    acc_seq[n_acc] = strtoull(fields[1], NULL, 10);
                    snprintf(acc_hash[n_acc], 65, "%s", fields[18]);
                    n_acc++;
                } else {
                    hist = 0;
                }
            }
        }
        free(fields);
        free(copy);
        if (!hist) break;
    }
    free(line);
    fclose(f);
    out->historical_valid = hist;
    if (!hist) {
        snprintf(out->reason, sizeof out->reason,
                 "the chain verifies but a record does not parse "
                 "under its era's vocabulary");
        return 0;
    }
    if (n_acc == 0) {
        out->authorization_valid = 1;
        snprintf(out->reason, sizeof out->reason,
                 "no acceptances recorded; no authorization was "
                 "exercised");
        return 0;
    }
    if (!greg_path) {
        out->authorization_valid = 0;
        snprintf(out->reason, sizeof out->reason,
                 "acceptances carry no implementation or policy "
                 "version (pre-provenance era; the pre-F-01 S9 rule "
                 "era): structurally and historically valid, "
                 "authorization validity NOT granted; the decisions "
                 "stand as made under the superseded policy");
        return 0;
    }
    gen_registry *r = gen_registry_open(greg_path, NULL);
    if (!r) {
        out->authorization_valid = 0;
        snprintf(out->reason, sizeof out->reason,
                 "the companion registry journal does not open; "
                 "authorization validity cannot be established");
        return 0;
    }
    for (size_t i = 0; i < n_acc; i++) {
        if (!gen_registry_acceptance_covered(r, acc_seq[i],
                                             acc_hash[i])) {
            snprintf(out->reason, sizeof out->reason,
                     "acceptance at GJN1 seq %llu has no protocol "
                     "provenance; it does not inherit authorization "
                     "validity",
                     acc_seq[i]);
            gen_registry_close(r);
            return 0;
        }
    }
    gen_registry_close(r);
    out->authorization_valid = 1;
    snprintf(out->reason, sizeof out->reason,
             "every acceptance is covered by versioned protocol "
             "provenance (implementation %s %s)",
             GEN_AUDIT_IMPL_ID, GEN_AUDIT_IMPL_VERSION);
    return 0;
}
