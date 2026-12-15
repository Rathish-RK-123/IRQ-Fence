/*
 * pl011.h - ARM PrimeCell PL011 UART HAL for IRQ-Fence (Raspberry Pi 4 / BCM2711).
 *
 * Replaces the proposal's 16550/port-I/O HAL (DD-01). Register offsets and
 * bits are from the ARM PL011 Technical Reference Manual (DDI 0183). The base
 * address comes from the command line; nothing here is hard-wired to a board.
 *
 * Invariant I3: this HAL is used only by the driver's handler thread, and
 * pl011_apply_imsc() is the only function that writes UARTIMSC during normal
 * operation. The one exception is pl011_quiesce_regs(), called from the fatal-
 * signal handler when the process is about to die (audit L3, DD-26).
 *
 * The HAL takes a pointer to the register block, so host tests can pass an
 * ordinary array instead of mapped device memory.
 */
#ifndef IRQF_PL011_H
#define IRQF_PL011_H

#include <stdbool.h>
#include <stdint.h>
#include "../../core/irqf_fsm.h"
#include "../../core/irqf_ring.h"

/* Byte offsets */
#define PL011_DR      0x000u
#define PL011_RSR     0x004u
#define PL011_FR      0x018u
#define PL011_IBRD    0x024u
#define PL011_FBRD    0x028u
#define PL011_LCRH    0x02Cu
#define PL011_CR      0x030u
#define PL011_IFLS    0x034u
#define PL011_IMSC    0x038u
#define PL011_RIS     0x03Cu
#define PL011_MIS     0x040u
#define PL011_ICR     0x044u
/* NOTE: the generic PrimeCell ID registers (+0xFE0..0xFFC) are NOT usable on
 * the BCM2711: its PL011 blocks are only 0x200 bytes apart, and reading
 * base+0xFE0 faulted on the target (evidence/pi/pl011_peek_1.txt). */
#define PL011_BLOCK_LEN 0x200u

/* FR */
#define PL011_FR_BUSY (1u << 3)
#define PL011_FR_RXFE (1u << 4)
#define PL011_FR_TXFF (1u << 5)
#define PL011_FR_TXFE (1u << 7)
/* LCR_H */
#define PL011_LCRH_FEN   (1u << 4)
#define PL011_LCRH_WLEN8 (3u << 5)
/* CR */
#define PL011_CR_UARTEN (1u << 0)
#define PL011_CR_LBE    (1u << 7)
#define PL011_CR_TXE    (1u << 8)
#define PL011_CR_RXE    (1u << 9)
/* Interrupt bits (IMSC/RIS/MIS/ICR) */
#define PL011_INT_RX  (1u << 4)
#define PL011_INT_TX  (1u << 5)
#define PL011_INT_RT  (1u << 6)
#define PL011_INT_FE  (1u << 7)
#define PL011_INT_PE  (1u << 8)
#define PL011_INT_BE  (1u << 9)
#define PL011_INT_OE  (1u << 10)
#define PL011_INT_ALL 0x7FFu
/* DR error bits */
#define PL011_DR_ERR  0xF00u

typedef struct {
    volatile uint32_t *regs;   /* mapped register block */
    uint32_t imsc;             /* shadow of the last IMSC write */
    bool     test_no_clear;    /* IRQF_TEST: never clear causes -> synthetic stuck source */
    /* data path (optional; NULL = count only): rx is produced here, tx consumed here */
    irqf_ring_t *rx;
    irqf_ring_t *tx;
    /* statistics */
    uint64_t rx_bytes, rx_errors, rx_drops, tx_bytes, service_calls;
    uint32_t mis_or;           /* OR of every MIS value seen (diagnostics) */
} pl011_t;

void       pl011_bind(pl011_t *p, volatile uint32_t *regs);
/* Async-signal-safe: one MMIO store IMSC = 0 so the UART stops driving its
 * interrupt output. Used by the driver's fatal-signal handler (audit L3). */
void       pl011_quiesce_regs(volatile uint32_t *regs);
/* In-block plausibility probe: reserved bits of FR/IFLS/IMSC read as zero and
 * the bus does not return all-ones. Never touches DR. */
bool       pl011_probe(pl011_t *p);
void       pl011_apply_imsc(pl011_t *p, uint32_t mask);   /* the only IMSC writer (I3) */
void       pl011_source_off(pl011_t *p);
void       pl011_source_on(pl011_t *p, uint32_t mask);
/* Disable, program 8N1 + FIFOs, enable with internal loopback (LBE) if loopback. */
bool       pl011_setup(pl011_t *p, uint32_t ibrd, uint32_t fbrd, bool loopback);
bool       pl011_put(pl011_t *p, uint8_t c);              /* false if TX FIFO full */
/* Move bytes from p->tx into the TX FIFO until it is full or the ring is empty.
 * If bytes remain and the source is on, enable the TX interrupt: the FIFO is
 * then full, so its level must pass down through the trigger and the PL011
 * raises TXRIS (level-crossing, not level, triggered). Returns bytes moved. */
size_t     pl011_tx_pump(pl011_t *p);
irqf_svc_t pl011_service(pl011_t *p);

/* ---- RC2: line format (termios integration through the pty bridge) -------
 * UARTCLK is ASSUMED to be 48 MHz (KNOWN_LIMITATIONS L-20: not read from the
 * firmware). With the internal loopback both ends share the divisor, so a
 * wrong clock changes the real bit rate but not the loopback result. */
#define PL011_UARTCLK_HZ 48000000u
#define PL011_LCRH_PEN   (1u << 1)
#define PL011_LCRH_EPS   (1u << 2)
#define PL011_LCRH_STP2  (1u << 3)
#define PL011_LCRH_WLEN_SHIFT 5u
#define PL011_CR_RTSEN   (1u << 14)
#define PL011_CR_CTSEN   (1u << 15)

typedef struct {
    uint32_t baud;       /* bits per second, > 0 */
    uint8_t  data_bits;  /* 5..8 */
    char     parity;     /* 'N', 'E' or 'O' */
    uint8_t  stop_bits;  /* 1 or 2 */
    bool     rtscts;     /* hardware flow control */
} pl011_format_t;

/* Packed register image of a format, so it crosses threads in ONE atomic word:
 * bits 0..15 IBRD, 16..21 FBRD, 22..27 LCRH bits 1..6 (PEN EPS STP2 FEN WLEN),
 * 28 RTSEN, 29 CTSEN, 31 valid. Pure functions, unit-tested. */
bool     pl011_format_encode(const pl011_format_t *f, uint32_t clk_hz, uint32_t *packed);
void     pl011_format_unpack(uint32_t packed, uint32_t *ibrd, uint32_t *fbrd,
                             uint32_t *lcrh, uint32_t *crflow);
/* Handler thread only (I3). Disable the UART, wait (bounded) for the shifter,
 * program IBRD/FBRD/LCRH (FIFOs on), restore CR with the flow bits and the
 * current loopback/enable bits. IMSC is NOT touched. Bytes in flight are lost
 * (TRM procedure). Returns true if the registers read back as written. */
bool     pl011_set_format(pl011_t *p, uint32_t packed);

#endif
