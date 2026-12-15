/*
 * irqf_ledger_store.h - persistent ledger state (RC2).
 *
 * Record (explicit little-endian byte layout, independent of struct padding):
 *   header 48 B : magic "IRQL" u32 | version u16 | header_len u16 | total_len u32 |
 *                 entry_count u32 | seq u64 | boot_id u64 | ncpu u32 | next_id u32 |
 *                 reserved u64 (0)
 *   cap_ppm     : IRQF_LEDGER_MAX_CPUS x u32
 *   entries     : IRQF_LEDGER_MAX_ENTRIES x 48 B :
 *                 used u8 | class u8 | reserved u16 | id u32 | cpu u32 | owner_pid i32 |
 *                 cost_ns u64 | tau_ns u64 | tau_min_ns u64 | tau_max_ns u64
 *   crc32       : u32, CRC-32/ISO-HDLC over every byte before it
 *
 * Files: two slots <dir>/ledger.A and <dir>/ledger.B; the slot is seq & 1.
 * A save writes <slot>.tmp, fsyncs it, renames it over <slot> and fsyncs the
 * directory. A crash at any point leaves the previous record of that slot (or
 * the other slot, one sequence number older) intact. Load decodes both slots,
 * rejects anything not exactly valid, and takes the valid one with the higher
 * seq. Nothing here runs in the interrupt path (only irqf-ledgerd uses it).
 */
#ifndef IRQF_LEDGER_STORE_H
#define IRQF_LEDGER_STORE_H

#include <stddef.h>
#include <stdint.h>
#include "irqf_ledger.h"

#define IRQF_LSTORE_MAGIC   0x4C515249u     /* bytes "IRQL" */
#define IRQF_LSTORE_VERSION 1u
#define IRQF_LSTORE_HDR     48u
#define IRQF_LSTORE_ENTRY   48u
#define IRQF_LSTORE_SIZE    (IRQF_LSTORE_HDR + 4u * IRQF_LEDGER_MAX_CPUS + \
                             IRQF_LSTORE_ENTRY * IRQF_LEDGER_MAX_ENTRIES + 4u)

typedef enum {
    IRQF_LS_OK = 0,
    IRQF_LS_ABSENT,       /* no file */
    IRQF_LS_SHORT,        /* truncated / wrong length */
    IRQF_LS_BADMAGIC,
    IRQF_LS_BADVERSION,
    IRQF_LS_BADCRC,       /* corrupted (or torn) */
    IRQF_LS_INVALID,      /* CRC fine but contents violate an invariant */
    IRQF_LS_IOERR
} irqf_lstore_st_t;

const char *irqf_lstore_st_name(irqf_lstore_st_t st);
uint32_t    irqf_crc32(const void *data, size_t len);

/* Pure encode/decode (unit-tested). encode returns IRQF_LSTORE_SIZE or 0 if
 * len is too small. decode never trusts the input: every field is checked. */
size_t           irqf_lstore_encode(const irqf_ledger_t *l, uint64_t seq, uint64_t boot_id,
                                    uint8_t *buf, size_t len);
irqf_lstore_st_t irqf_lstore_decode(const uint8_t *buf, size_t len, irqf_ledger_t *out,
                                    uint64_t *seq, uint64_t *boot_id);

/* File layer (POSIX). */
int irqf_lstore_save(const char *dir, const irqf_ledger_t *l, uint64_t seq, uint64_t boot_id);

typedef struct {
    irqf_lstore_st_t st[2];   /* slot A, slot B */
    uint64_t         seq[2];
    int              chosen;  /* 0 = A, 1 = B, -1 = none valid */
} irqf_lstore_report_t;

/* Load the newest valid record. Returns IRQF_LS_OK (out/seq/boot_id set) or
 * the status of the newest slot if neither is valid (IRQF_LS_ABSENT if both
 * files are missing). */
irqf_lstore_st_t irqf_lstore_load(const char *dir, irqf_ledger_t *out, uint64_t *seq,
                                  uint64_t *boot_id, irqf_lstore_report_t *rep);

#endif
