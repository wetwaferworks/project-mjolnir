/* Genesis journal (GJN1) implementation: see gen_journal.h and
 * genesis/docs/JOURNAL-MAPPING.md S3. The hash is the SHA-256 of
 * every byte before the final "|hash"; prev is the previous line's
 * hash (64 zeros on line 1). */
#define _POSIX_C_SOURCE 200809L /* getline */
#include "genesis/gen_journal.h"

#include "mjolnir/mj_hash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct gen_journal {
    char *path;
    char head[65];
    size_t count;
};

static const char GEN_ZERO_HASH[65] =
    "0000000000000000000000000000000000000000000000000000000000000000";

/* Split a line into fields by '|'. Returns the field count, or -1. */
static int split_fields(char *line, char *fields[], int maxf) {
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

/* Verify one line against the expected seq and prev; on success copy
 * its hash into out_hash. Line is modified (field splitting). */
static int verify_line(char *line, size_t len, uint64_t seq,
                       const char *prev, char out_hash[65]) {
    /* the hash covers every byte before the final "|hash" */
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
    /* structural check on a scratch copy of the covered bytes */
    char *copy = (char *)malloc(len - 65 + 1);
    if (!copy) return -1;
    memcpy(copy, line, len - 65);
    copy[len - 65] = '\0';
    char *fields[20];
    int nf = split_fields(copy, fields, 20);
    int ok = (nf == 18); /* the covered fields; hash is the 19th */
    if (ok && strcmp(fields[0], "GJN1") != 0) ok = 0;
    if (ok) {
        char seqbuf[24];
        snprintf(seqbuf, sizeof seqbuf, "%llu",
                 (unsigned long long)seq);
        if (strcmp(fields[1], seqbuf) != 0) ok = 0;
        if (strcmp(fields[2], prev) != 0) ok = 0;
    }
    free(copy);
    return ok ? 0 : -1;
}

int gen_journal_verify_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char prev[65];
    memcpy(prev, GEN_ZERO_HASH, 65);
    uint64_t seq = 1;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    int rc = 0;
    while ((len = getline(&line, &cap, f)) > 0) {
        if (len > 0 && line[len - 1] == '\n') line[--len] = '\0';
        char h[65];
        if (verify_line(line, (size_t)len, seq, prev, h) != 0) {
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

gen_journal *gen_journal_open(const char *path) {
    FILE *f = fopen(path, "ab");
    if (!f) return NULL;
    fclose(f);
    if (gen_journal_verify_file(path) != 0) return NULL;
    gen_journal *j = (gen_journal *)calloc(1, sizeof(*j));
    if (!j) return NULL;
    j->path = (char *)malloc(strlen(path) + 1);
    if (!j->path) {
        free(j);
        return NULL;
    }
    strcpy(j->path, path);
    /* recover head and count */
    memcpy(j->head, GEN_ZERO_HASH, 65);
    j->count = 0;
    f = fopen(path, "rb");
    if (f) {
        char *line = NULL;
        size_t cap = 0;
        ssize_t len;
        while ((len = getline(&line, &cap, f)) > 0) {
            if (len > 0 && line[len - 1] == '\n') line[--len] = '\0';
            if (len >= 64) {
                memcpy(j->head, line + len - 64, 64);
                j->head[64] = '\0';
            }
            j->count++;
        }
        free(line);
        fclose(f);
    }
    return j;
}

void gen_journal_close(gen_journal *j) {
    if (!j) return;
    free(j->path);
    free(j);
}

static int field_ok(const char *s) {
    if (!s) return 0;
    for (const char *p = s; *p; p++)
        if (*p == '|' || *p == '\n' || *p == '\r') return 0;
    return 1;
}

int gen_journal_append(gen_journal *j, const gen_journal_record *r) {
    const char *fields[16] = {
        r->txn, r->when, r->kind, r->policy, r->grader, r->batch,
        r->start, r->candidate, r->update, r->loss_pre, r->loss_post,
        r->shift, r->gates, r->outcome, r->notes, NULL
    };
    for (int i = 0; i < 15; i++)
        if (!field_ok(fields[i])) return -1;
    char body[8192];
    int n = snprintf(body, sizeof body, "GJN1|%llu|%s",
                     (unsigned long long)(j->count + 1), j->head);
    if (n < 0) return -1;
    for (int i = 0; i < 15; i++) {
        int w = snprintf(body + n, sizeof body - (size_t)n, "|%s",
                         fields[i]);
        if (w < 0 || (size_t)(n + w) >= sizeof body) return -1;
        n += w;
    }
    char hex[MJ_SHA256_HEX];
    mj_sha256_hex(body, (size_t)n, hex);
    FILE *f = fopen(j->path, "ab");
    if (!f) return -1;
    int rc = -1;
    if (fprintf(f, "%s|%s\n", body, hex) >= 0 && fclose(f) == 0) {
        memcpy(j->head, hex, 65);
        j->count++;
        rc = 0;
        f = NULL;
    }
    if (f) fclose(f);
    return rc;
}

void gen_journal_head(const gen_journal *j, char out[65]) {
    memcpy(out, j->head, 65);
}

size_t gen_journal_count(const gen_journal *j) { return j->count; }
