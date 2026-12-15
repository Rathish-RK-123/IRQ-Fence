/*
 * irqf_mirror.h - durable on-disk mirror of the latch record (POSIX).
 * write tmp -> fsync -> rename -> fsync(dir), so a power cut leaves either
 * the old or the new file, never a torn one. Used so a latch survives reboot
 * (gate E10), because the shared-memory region does not.
 */
#ifndef IRQF_MIRROR_H
#define IRQF_MIRROR_H

#include <stdbool.h>
#include "irqf_record.h"

bool irqf_mirror_save(const char *path, const irqf_rec_t *r);
bool irqf_mirror_load(const char *path, irqf_rec_t *r);   /* false if absent or bad CRC */

/* Tri-state read. ABSENT only when the file does not exist (ENOENT); a file that
 * exists but cannot be read, is short, or fails magic/version/CRC is CORRUPT,
 * which the driver must treat as LATCHED (fail safe, proposal: corrupt -> LATCHED). */
typedef enum { IRQF_MIRROR_ABSENT = 0, IRQF_MIRROR_OK = 1, IRQF_MIRROR_CORRUPT = -1 } irqf_mirror_st_t;
irqf_mirror_st_t irqf_mirror_read(const char *path, irqf_rec_t *r);

#endif
