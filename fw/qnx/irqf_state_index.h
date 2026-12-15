/*
 * irqf_state_index.h - index of the registrations that have a fault record in
 * irqf-svcd's state directory (POSIX file I/O; used by fw/qnx/irqf_svc_server.c).
 *
 * Why: a fault record that is LOST (deleted file, restored backup without it,
 * wiped directory) would otherwise look like "never registered" and let a
 * LATCHED device start ARMED. With the index, a missing record of a name the
 * index knows is treated as CORRUPT (fail-safe LATCHED, reason record-corrupt).
 *
 * File <state_dir>/irqf.index, text, written atomically (temp + fsync + rename
 * + directory fsync) whenever a name is added or the status changes:
 *     IRQF-STATE-INDEX 1
 *     STATUS OK|LOST
 *     <name>                one line per registration with a record
 *     END <count> <crc16>   CRC-16/CCITT-FALSE over every byte before "END"
 *
 * Status (persisted, so a restart cannot forget a doubt):
 *   OK    index valid; or absent and rebuilt from the *.rec files present
 *         (default mode); or absent in an empty directory (default mode: a
 *         first start - indistinguishable from a wiped directory, see L-67)
 *   LOST  index corrupt, or absent in strict mode, or a LOST index read back:
 *         any registration WITHOUT a valid record starts LATCHED (fail safe)
 *         until an operator runs 'irqf-svcd -I' (declares the records
 *         present to be the complete state) - registrations with a valid
 *         record keep their recorded state
 */
#ifndef IRQF_STATE_INDEX_H
#define IRQF_STATE_INDEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../../include/irqf/irqf_api.h"

#define IRQF_SIDX_MAX 256u

typedef enum { IRQF_SIDX_OK = 0, IRQF_SIDX_LOST = 1 } irqf_sidx_status_t;

typedef struct {
    char dir[200];
    char names[IRQF_SIDX_MAX][IRQF_NAME_MAX];
    uint32_t n;
    irqf_sidx_status_t status;
    bool rebuilt;              /* names re-collected from the record files */
} irqf_sidx_t;

/* Load (or create/rebuild) the index of 'dir'. Returns false only on an I/O
 * error that prevents a usable state directory; 'msg' explains every
 * non-trivial outcome. */
bool irqf_sidx_load(irqf_sidx_t *x, const char *dir, bool strict, char *msg, size_t msgn);
bool irqf_sidx_has(const irqf_sidx_t *x, const char *name);
/* Add 'name' and rewrite the index atomically. False if full or on I/O error. */
bool irqf_sidx_add(irqf_sidx_t *x, const char *name);
/* Write the current index (used by 'irqf-svcd -I' after setting status OK). */
bool irqf_sidx_write(const irqf_sidx_t *x);

#endif
