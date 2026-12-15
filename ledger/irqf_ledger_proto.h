/*
 * irqf_ledger_proto.h - text protocol of the ledger resource manager
 * (/dev/irqf/ledger, gate E8). Portable C11, no OS calls, unit-tested.
 *
 * One command per write():
 *   admit <cpu> <A|B|C> <cost_ns> <tau_ns> <tau_max_ns>
 *   release <id>
 * A write succeeds only if the command was accepted; otherwise it fails with
 * an errno (EINVAL parse error, EBUSY no capacity: nothing changed, ENOSPC too
 * many admissions on this descriptor, ENOENT id not owned by this descriptor).
 * read() returns the last result of this descriptor plus the ledger table.
 *
 * Ownership: admissions belong to the open descriptor (OCB) that made them.
 * Only that descriptor may release them, and closing it (or the client dying)
 * releases them all, so a crashed client cannot leak interrupt budget.
 */
#ifndef IRQF_LEDGER_PROTO_H
#define IRQF_LEDGER_PROTO_H

#include <stddef.h>
#include <stdint.h>
#include "irqf_ledger.h"

#define IRQF_PROTO_MAX_OWNED 8u
#define IRQF_PROTO_RESULT    96u

typedef struct {
    uint32_t ids[IRQF_PROTO_MAX_OWNED];
    unsigned n;
    char     last[IRQF_PROTO_RESULT];   /* result line of the last command */
} irqf_proto_client_t;

void irqf_proto_client_init(irqf_proto_client_t *c);

/* Execute one command line (need not be NUL-terminated; len bytes).
 * Returns 0 (EOK) or an errno value. Always updates c->last. */
int irqf_proto_exec(irqf_ledger_t *l, irqf_proto_client_t *c, const char *line, size_t len);

/* RC2: the same, recording pid as the owner of an admission. If pid owns a
 * restored (orphan) entry with identical parameters, that entry is adopted by
 * this descriptor ("ok adopt id=N") instead of admitting the load again. */
int irqf_proto_exec_as(irqf_ledger_t *l, irqf_proto_client_t *c, const char *line, size_t len,
                       int32_t pid);

/* Release every admission owned by c (descriptor closed). Returns the count. */
unsigned irqf_proto_client_close(irqf_ledger_t *l, irqf_proto_client_t *c);

/* Render "last result + table" into out (always NUL-terminated).
 * Returns the length written (excluding the NUL). */
size_t irqf_proto_render(const irqf_ledger_t *l, const irqf_proto_client_t *c,
                         char *out, size_t outlen);

#endif
