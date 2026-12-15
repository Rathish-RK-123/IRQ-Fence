/* pl011.c - see pl011.h. Portable C11; all hardware access via the volatile pointer. */
#include "pl011.h"

static inline uint32_t rd(const pl011_t *p, uint32_t off)
{
    return p->regs[off / 4u];
}

static inline void wr(pl011_t *p, uint32_t off, uint32_t v)
{
    p->regs[off / 4u] = v;
}

void pl011_bind(pl011_t *p, volatile uint32_t *regs)
{
    p->regs = regs;
    p->imsc = 0u;
    p->test_no_clear = false;
    p->rx = NULL;
    p->tx = NULL;
    p->rx_bytes = p->rx_errors = p->rx_drops = p->tx_bytes = p->service_calls = 0u;
    p->mis_or = 0u;
}

void pl011_quiesce_regs(volatile uint32_t *regs)
{
    regs[PL011_IMSC / 4u] = 0u;
}

bool pl011_probe(pl011_t *p)
{
    uint32_t fr = rd(p, PL011_FR);
    uint32_t ifls = rd(p, PL011_IFLS);
    uint32_t imsc = rd(p, PL011_IMSC);
    if (fr == 0xFFFFFFFFu || ifls == 0xFFFFFFFFu) {
        return false;
    }
    /* Reserved bits read as zero. NOTE: the BCM2711 PL011 resets IFLS to
     * 0x492 (bits 6..11 used, unlike the ARM TRM's 6-bit field), observed in
     * evidence/pi/pl011_peek_2.txt, so IFLS is checked as a 12-bit field. */
    return (fr & ~0x1FFu) == 0u && (ifls & ~0xFFFu) == 0u && (imsc & ~PL011_INT_ALL) == 0u;
}

void pl011_apply_imsc(pl011_t *p, uint32_t mask)
{
    mask &= PL011_INT_ALL;
    p->imsc = mask;
    wr(p, PL011_IMSC, mask);
}

void pl011_source_off(pl011_t *p)
{
    pl011_apply_imsc(p, 0u);
    wr(p, PL011_ICR, PL011_INT_ALL);
}

void pl011_source_on(pl011_t *p, uint32_t mask)
{
    pl011_apply_imsc(p, mask);
}

bool pl011_setup(pl011_t *p, uint32_t ibrd, uint32_t fbrd, bool loopback)
{
    pl011_source_off(p);
    wr(p, PL011_CR, 0u);                      /* disable before reprogramming */
    for (unsigned i = 0u; (rd(p, PL011_FR) & PL011_FR_BUSY) != 0u; i++) {
        if (i > 100000u) {
            /* RC2 D14: BUSY also stays set while bytes sit in the TX FIFO of a
             * DISABLED UART (stranded by a transmitter that stopped shifting,
             * then CR = 0). They can never drain, so flush them (FEN = 0) and
             * look again; only a BUSY that survives the flush is a failure. */
            wr(p, PL011_LCRH, 0u);
            for (unsigned j = 0u; (rd(p, PL011_FR) & PL011_FR_BUSY) != 0u; j++) {
                if (j > 100000u) {
                    return false;             /* bounded wait: never hang the handler */
                }
            }
            break;
        }
    }
    wr(p, PL011_LCRH, 0u);                    /* flush FIFOs */
    wr(p, PL011_IBRD, ibrd);
    wr(p, PL011_FBRD, fbrd & 0x3Fu);
    wr(p, PL011_LCRH, PL011_LCRH_WLEN8 | PL011_LCRH_FEN);
    /* RX and TX at 1/2; keep the BCM-specific upper IFLS bits as found */
    wr(p, PL011_IFLS, (rd(p, PL011_IFLS) & ~0x3Fu) | (2u << 3) | 2u);
    wr(p, PL011_ICR, PL011_INT_ALL);
    uint32_t cr = PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE;
    if (loopback) {
        cr |= PL011_CR_LBE;                   /* internal loopback: no pins touched */
    }
    wr(p, PL011_CR, cr);
    /* read-back check: proves the block is mapped and writable. It does NOT
     * prove UARTCLK runs (registers sit on the APB clock, RC2 D14); with the
     * internal loopback the caller runs a one-byte self-test for that. */
    return (rd(p, PL011_CR) & 0xFFFFu) == cr && (rd(p, PL011_IBRD) & 0xFFFFu) == ibrd;
}

bool pl011_put(pl011_t *p, uint8_t c)
{
    if (rd(p, PL011_FR) & PL011_FR_TXFF) {
        return false;
    }
    wr(p, PL011_DR, c);
    p->tx_bytes++;
    return true;
}

irqf_svc_t pl011_service(pl011_t *p)
{
    p->service_calls++;
    uint32_t mis = rd(p, PL011_MIS);
    p->mis_or |= mis;
    if (mis == 0xFFFFFFFFu || (mis & ~PL011_INT_ALL) != 0u) {
        return IRQF_SVC_HAL_ERROR;            /* bus error / reserved bits */
    }
    if (mis == 0u) {
        return IRQF_SVC_IDLE;                 /* unproductive pass */
    }
    if (mis & (PL011_INT_RX | PL011_INT_RT)) {
        /* bounded drain: at most one FIFO (32 entries) per pass */
        for (unsigned n = 0u; n < 32u && !(rd(p, PL011_FR) & PL011_FR_RXFE); n++) {
            uint32_t d = rd(p, PL011_DR);
            if (d & PL011_DR_ERR) {
                p->rx_errors++;
            }
            uint8_t b = (uint8_t)d;
            if (p->rx != NULL && irqf_ring_put(p->rx, &b, 1u) != 1u) {
                p->rx_drops++;                /* client not reading: counted, never blocks */
            }
            p->rx_bytes++;
        }
    }
    if (!p->test_no_clear) {
        if (mis & PL011_INT_TX) {
            /* stop asking for TX interrupts; pl011_tx_pump() re-enables
             * them while the TX ring still holds data */
            pl011_apply_imsc(p, p->imsc & ~PL011_INT_TX);
        }
        wr(p, PL011_ICR, mis);
    }
    return IRQF_SVC_PRODUCTIVE;
}

bool pl011_format_encode(const pl011_format_t *f, uint32_t clk_hz, uint32_t *packed)
{
    if (f->baud == 0u || clk_hz == 0u || f->data_bits < 5u || f->data_bits > 8u ||
        (f->stop_bits != 1u && f->stop_bits != 2u) ||
        (f->parity != 'N' && f->parity != 'E' && f->parity != 'O')) {
        return false;
    }
    /* divisor in 1/64 units, rounded: 4 * clk / baud (64 * clk / (16 * baud)) */
    uint64_t div = (4ull * clk_hz + f->baud / 2u) / f->baud;
    uint64_t ibrd = div >> 6;
    uint64_t fbrd = div & 0x3Fu;
    if (ibrd == 0u || ibrd > 0xFFFFu || (ibrd == 0xFFFFu && fbrd != 0u)) {
        return false;                         /* baud outside what the divisor can express */
    }
    uint32_t lcrh = PL011_LCRH_FEN | ((uint32_t)(f->data_bits - 5u) << PL011_LCRH_WLEN_SHIFT);
    if (f->parity != 'N') {
        lcrh |= PL011_LCRH_PEN;
        if (f->parity == 'E') {
            lcrh |= PL011_LCRH_EPS;
        }
    }
    if (f->stop_bits == 2u) {
        lcrh |= PL011_LCRH_STP2;
    }
    uint32_t w = (uint32_t)ibrd | ((uint32_t)fbrd << 16) | (((lcrh >> 1) & 0x3Fu) << 22);
    if (f->rtscts) {
        w |= (1u << 28) | (1u << 29);
    }
    *packed = w | (1u << 31);
    return true;
}

void pl011_format_unpack(uint32_t packed, uint32_t *ibrd, uint32_t *fbrd,
                         uint32_t *lcrh, uint32_t *crflow)
{
    *ibrd = packed & 0xFFFFu;
    *fbrd = (packed >> 16) & 0x3Fu;
    *lcrh = ((packed >> 22) & 0x3Fu) << 1;
    *crflow = ((packed & (1u << 28)) ? PL011_CR_RTSEN : 0u) |
              ((packed & (1u << 29)) ? PL011_CR_CTSEN : 0u);
}

bool pl011_set_format(pl011_t *p, uint32_t packed)
{
    if ((packed & (1u << 31)) == 0u) {
        return false;
    }
    uint32_t ibrd, fbrd, lcrh, crflow;
    pl011_format_unpack(packed, &ibrd, &fbrd, &lcrh, &crflow);
    uint32_t cr = rd(p, PL011_CR) & 0xFFFFu;
    uint32_t keep = cr & (PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE | PL011_CR_LBE);
    wr(p, PL011_CR, cr & ~PL011_CR_UARTEN);  /* TRM: disable before changing LCRH */
    for (unsigned i = 0u; (rd(p, PL011_FR) & PL011_FR_BUSY) != 0u; i++) {
        if (i > 20000u) {
            break;                            /* bounded: the bytes in flight are lost */
        }
    }
    wr(p, PL011_LCRH, 0u);                    /* FEN = 0 flushes the FIFOs */
    wr(p, PL011_IBRD, ibrd);
    wr(p, PL011_FBRD, fbrd);
    wr(p, PL011_LCRH, lcrh);                  /* LCRH write latches IBRD/FBRD */
    uint32_t ncr = keep | crflow;
    wr(p, PL011_CR, ncr);
    return (rd(p, PL011_IBRD) & 0xFFFFu) == ibrd && (rd(p, PL011_FBRD) & 0x3Fu) == fbrd &&
           (rd(p, PL011_LCRH) & 0xFFu) == lcrh && (rd(p, PL011_CR) & 0xFFFFu) == ncr;
}

size_t pl011_tx_pump(pl011_t *p)
{
    if (p->tx == NULL) {
        return 0u;
    }
    size_t moved = 0u;
    uint8_t b;
    while (!(rd(p, PL011_FR) & PL011_FR_TXFF) && irqf_ring_get(p->tx, &b, 1u) == 1u) {
        wr(p, PL011_DR, b);
        p->tx_bytes++;
        moved++;
    }
    if (p->imsc != 0u && irqf_ring_count(p->tx) != 0u && !(p->imsc & PL011_INT_TX)) {
        pl011_apply_imsc(p, p->imsc | PL011_INT_TX);
    }
    return moved;
}