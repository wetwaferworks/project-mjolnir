/* Genesis journal (GJN1): the hash-chained record format of
 * genesis/docs/JOURNAL-MAPPING.md. Genesis keeps its own journal
 * file in Phase I/II; this is not MJL1 and no MJL1 reader is expected
 * to parse it. Appends verify the existing chain first and refuse on
 * a broken chain. Records are append-only.
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#ifndef GEN_JOURNAL_H
#define GEN_JOURNAL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gen_journal gen_journal;

/* One record's fields (all strings are borrowed; "-" means absent).
 * Field order on the line:
 * GJN1|seq|prev|txn|when|kind|policy|grader|batch|start|candidate|
 * update|loss_pre|loss_post|shift|gates|outcome|notes|hash */
typedef struct gen_journal_record {
    const char *txn;
    const char *when;      /* UTC YYYY-MM-DDTHH:MM:SSZ */
    const char *kind;      /* "ponder" or "learn" */
    const char *policy;
    const char *grader;
    const char *batch;     /* batch digest + provenance class */
    const char *start;     /* starting checkpoint digest */
    const char *candidate; /* candidate checkpoint digest or "-" */
    const char *update;    /* trainable families + optimizer id */
    const char *loss_pre;  /* learn records reaching S10: L_val(start),
                            * the acceptance baseline (S5.2.4). Records
                            * written before the 2026-12-11 F-01
                            * correction carried the training-batch
                            * loss here instead; the line format is
                            * unchanged and old records still verify. */
    const char *loss_post; /* learn records: L_val(candidate) */
    const char *shift;
    const char *gates;
    const char *outcome;   /* accepted | rolled-back | aborted | ponder */
    const char *notes;
} gen_journal_record;

/* Open (creating if needed) and verify the chain. NULL on a broken
 * chain or an unreadable file. */
gen_journal *gen_journal_open(const char *path);
void gen_journal_close(gen_journal *j);

/* Append one record. Returns 0 on success. Refuses fields containing
 * '|' or a newline (strict format). */
int gen_journal_append(gen_journal *j, const gen_journal_record *r);

/* The current chain head (64 hex chars + NUL), or the zero hash for
 * an empty journal. */
void gen_journal_head(const gen_journal *j, char out[65]);
size_t gen_journal_count(const gen_journal *j);

/* Verify a journal file's whole chain. Returns 0 when intact. */
int gen_journal_verify_file(const char *path);

#ifdef __cplusplus
}
#endif
#endif
