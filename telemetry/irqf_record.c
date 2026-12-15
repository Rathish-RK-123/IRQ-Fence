/* irqf_record.c - see irqf_record.h */
#include <string.h>
#include "irqf_record.h"

_Static_assert(sizeof(_Atomic uint8_t) == 1u, "phase must stay one byte");
_Static_assert(offsetof(irqf_region_t, copy) == 8u, "region layout is shared with the guard");
_Static_assert(sizeof(irqf_rec_t) == 32u, "record is 32 bytes on disk (mirror files)");
_Static_assert(offsetof(irqf_rec_t, crc) == 24u, "CRC covers exactly the first 24 bytes");
_Static_assert(offsetof(irqf_region_t, heartbeat) == 72u, "heartbeat follows the two copies");
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2 || ATOMIC_LONG_LOCK_FREE == 2,
               "heartbeat is read by another process: must be lock-free");

/* Audit A3: bitwise CRC-16/CCITT-FALSE (Barr ch. 6, the non-table form). The
 * earlier lazily-built table was shared mutable state initialised without
 * synchronisation (a data race if two threads ever saved concurrently). The
 * record is 24 bytes, so the bitwise loop costs ~200 shifts per save. */
uint16_t irqf_crc16_update(uint16_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    while (len--) {
        crc = (uint16_t)(crc ^ (uint16_t)((uint16_t)*p++ << 8));
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}
uint16_t irqf_crc16(const void *data, size_t len)
{
    return irqf_crc16_update(0xFFFFu, data, len);
}

static uint16_t rec_crc(const irqf_rec_t *r)
{
    return irqf_crc16(r, offsetof(irqf_rec_t, crc));
}

bool irqf_rec_valid(const irqf_rec_t *r)
{
    return r->magic == IRQF_REC_MAGIC && r->version == IRQF_REC_VERSION &&
           r->crc == rec_crc(r);
}

/* Sequence comparison that survives wrap-around. */
static bool seq_newer(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

bool irqf_rec_load(const irqf_region_t *g, irqf_rec_t *out)
{
    bool v0 = irqf_rec_valid(&g->copy[0]);
    bool v1 = irqf_rec_valid(&g->copy[1]);
    if (!v0 && !v1) {
        return false;
    }
    if (v0 && v1) {
        *out = seq_newer(g->copy[1].seq, g->copy[0].seq) ? g->copy[1] : g->copy[0];
    } else {
        *out = v0 ? g->copy[0] : g->copy[1];
    }
    return true;
}

bool irqf_rec_blank(const irqf_region_t *g)
{
    return g->copy[0].magic != IRQF_REC_MAGIC && g->copy[1].magic != IRQF_REC_MAGIC;
}

int irqf_rec_save(irqf_region_t *g, uint8_t latched, uint8_t reason,
                  uint16_t strikes, uint16_t crashes, uint64_t t_ns)
{
    irqf_rec_t cur;
    uint32_t seq = 0u;
    int idx = 0;

    if (irqf_rec_load(g, &cur)) {
        seq = cur.seq + 1u;
        /* write over the copy that is NOT the current newest one */
        idx = (irqf_rec_valid(&g->copy[0]) && g->copy[0].seq == cur.seq) ? 1 : 0;
    }

    irqf_rec_t r;
    memset(&r, 0, sizeof r);
    r.magic = IRQF_REC_MAGIC;
    r.version = IRQF_REC_VERSION;
    r.latched = latched;
    r.reason = reason;
    r.seq = seq;
    r.strikes = strikes;
    r.crashes = crashes;
    r.t_ns = t_ns;
    r.crc = rec_crc(&r);
    g->copy[idx] = r;
    return idx;
}

bool irqf_phase_is_device_evidence(uint8_t phase)
{
    return phase == IRQF_PH_SERVICE || phase == IRQF_PH_RESET;
}
