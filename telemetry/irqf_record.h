/*
 * irqf_record.h - persistent latch record and run-phase byte (invariant I1).
 *
 * Layout (DD-07, the proposal gives no layout): a shared region holding a
 * phase byte and two copies of a CRC-protected record. Writes alternate
 * between the copies, so a crash during a write always leaves the other
 * copy valid. The reader picks the valid copy with the higher sequence.
 *
 * CRC: CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), bitwise method (audit
 * A3), as in Barr, "Programming Embedded Systems in C and C++", ch. 6. Check
 * value of "123456789" is 0x29B1.
 */
#ifndef IRQF_RECORD_H
#define IRQF_RECORD_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IRQF_REC_MAGIC   0x46515249u /* "IRQF" little-endian */
#define IRQF_REC_VERSION 1u

/* Run phase (I1). Only a death in SERVICE or RESET is device evidence. */
enum {
    IRQF_PH_NONE    = 0, /* driver not running / clean exit */
    IRQF_PH_START   = 1, /* attached, not yet serving */
    IRQF_PH_IDLE    = 2, /* blocked in MsgReceivePulse */
    IRQF_PH_SERVICE = 3, /* touching device registers in a service pass */
    IRQF_PH_RESET   = 4, /* probe/reset of the device */
    IRQF_PH_STOPPED = 5  /* orderly stop */
};

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint8_t  latched;   /* 1 = LATCHED */
    uint8_t  reason;    /* irqf_reason_t */
    uint32_t seq;       /* increments on every save */
    uint16_t strikes;
    uint16_t crashes;
    uint64_t t_ns;      /* CLOCK_MONOTONIC at save (boot-relative) */
    uint16_t crc;       /* CRC over all bytes before this field */
    uint16_t pad;
    uint32_t pad2;      /* audit R3: was implicit trailing padding (unspecified
                           bytes written to the mirror); now explicit and zeroed.
                           Same 32-byte layout, so existing records stay valid. */
} irqf_rec_t;

typedef struct {
    /* Audit A2: shared between two processes (driver writes, guard reads after
     * the driver dies). An atomic byte, release store / acquire load; it was
     * 'volatile', which gives no inter-thread ordering in C11. */
    _Atomic uint8_t phase;
    uint8_t  pad[7];
    irqf_rec_t copy[2];   /* written only by whichever process is alive: the
                             driver while it runs, the guard after it died */
    /* Health monitoring (RC1): the driver increments this on every pass of its
     * event loop (at least every 50 ms, the sentinel period). The guard treats
     * a heartbeat that stops advancing as a hung driver. Relaxed atomics: only
     * progress matters, no other data is published through it. */
    _Atomic uint64_t heartbeat;
} irqf_region_t;

uint16_t irqf_crc16(const void *data, size_t len);
uint16_t irqf_crc16_update(uint16_t crc, const void *data, size_t len);

bool irqf_rec_valid(const irqf_rec_t *r);

/* Save into the older/invalid copy. Returns the copy index written. */
int  irqf_rec_save(irqf_region_t *g, uint8_t latched, uint8_t reason,
                   uint16_t strikes, uint16_t crashes, uint64_t t_ns);

/* Load the newest valid copy. Returns false if neither copy is valid
 * (a fresh region, or corruption: the caller decides which, see DD-07). */
bool irqf_rec_load(const irqf_region_t *g, irqf_rec_t *out);

/* True if neither copy has the magic number (never written). */
bool irqf_rec_blank(const irqf_region_t *g);

/* I1: does a death observed in this phase count against the device? */
bool irqf_phase_is_device_evidence(uint8_t phase);

#endif
