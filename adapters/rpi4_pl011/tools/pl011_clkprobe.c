/*
 * pl011_clkprobe.c - RC2 diagnostic: is the PL011 UART2 transmitter clocked?
 *
 * Register reads and writes go over the APB bus and succeed even if UARTCLK
 * (the baud reference) is stopped, so a register read-back cannot prove the
 * UART works. This tool sends ONE byte in INTERNAL LOOPBACK (LBE: no pin is
 * driven) with interrupts masked (IMSC = 0) and watches FR:
 *   TX FIFO drains + byte comes back  -> CLOCKED (and the elapsed time),
 *   nothing moves within 200 ms       -> NOT CLOCKED.
 * It first flushes FIFOs left stranded in a disabled UART (CR = 0, LCRH = 0),
 * and always leaves the block quiesced (CR = 0, IMSC = 0, causes cleared,
 * FIFOs flushed). UART2 (0xfe201400) only; run it only while no driver uses
 * UART2 (devc-irqf attaches vector 153 EXCLUSIVE; the caller checks).
 * Needs PROCMGR_AID_MEM_PHYS (root).
 *
 *   pl011-clkprobe          probe (above)
 *   pl011-clkprobe strand   D14 reproduction: leave 32 bytes stranded in the
 *                           TX FIFO of the DISABLED UART (CR = 0, FEN = 1),
 *                           the state a stalled run leaves behind; the next
 *                           driver start must recover from it.
 */
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <sys/mman.h>

#define DR 0x00u
#define FR 0x18u
#define IBRD 0x24u
#define FBRD 0x28u
#define LCRH 0x2Cu
#define CR 0x30u
#define IMSC 0x38u
#define ICR 0x44u
#define FR_BUSY (1u << 3)
#define FR_RXFE (1u << 4)
#define FR_TXFE (1u << 7)

static volatile uint32_t *g;
static uint32_t rd(unsigned o) { return g[o / 4u]; }
static void wr(unsigned o, uint32_t v) { g[o / 4u] = v; }

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    volatile uint32_t *r = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0,
                                              0xFE201000ull);
    if (r == MAP_FAILED) {
        perror("mmap_device_memory");
        return 1;
    }
    g = r + 0x400u / 4u;                                   /* UART2 = 0xfe201400 */
    printf("before:   FR=0x%03x CR=0x%04x LCRH=0x%02x IMSC=0x%03x\n", rd(FR), rd(CR), rd(LCRH), rd(IMSC));
    if (argc > 1 && strcmp(argv[1], "strand") == 0) {
        wr(IMSC, 0u);
        wr(CR, 0u);
        wr(LCRH, 0u);
        wr(LCRH, (3u << 5) | (1u << 4));
        for (int i = 0; i < 40 && !(rd(FR) & (1u << 5)); i++) {
            wr(DR, 0x55u);                                 /* queued, never sent: UART disabled */
        }
        printf("stranded: FR=0x%03x (BUSY %s, TXFF %s) CR=0x%04x\n", rd(FR),
               (rd(FR) & FR_BUSY) ? "set" : "clear", (rd(FR) & (1u << 5)) ? "set" : "clear", rd(CR));
        munmap_device_memory((void *)r, 0x1000);
        return 0;
    }
    wr(IMSC, 0u);
    wr(CR, 0u);
    wr(LCRH, 0u);                                          /* FEN = 0: flush both FIFOs */
    printf("flushed:  FR=0x%03x (BUSY %s)\n", rd(FR), (rd(FR) & FR_BUSY) ? "STILL SET" : "clear");
    wr(IBRD, 26u);                                         /* 115200 @ 48 MHz (assumed) */
    wr(FBRD, 3u);
    wr(LCRH, (3u << 5) | (1u << 4));                       /* 8 bits, FIFOs on */
    wr(ICR, 0x7FFu);
    wr(CR, (1u << 0) | (1u << 7) | (1u << 8) | (1u << 9)); /* UARTEN LBE TXE RXE */
    printf("enabled:  FR=0x%03x CR=0x%04x\n", rd(FR), rd(CR));
    uint64_t t0 = now_ns(), t_tx = 0u, t_rx = 0u;
    wr(DR, 0xA5u);
    while (now_ns() - t0 < 200000000ull) {
        uint32_t fr = rd(FR);
        if (t_tx == 0u && (fr & FR_TXFE) && !(fr & FR_BUSY)) {
            t_tx = now_ns() - t0;
        }
        if (t_rx == 0u && !(fr & FR_RXFE)) {
            t_rx = now_ns() - t0;
        }
        if (t_tx != 0u && t_rx != 0u) {
            break;
        }
    }
    uint32_t fr = rd(FR);
    uint32_t got = (fr & FR_RXFE) ? 0xFFFFFFFFu : rd(DR);  /* our own loopback byte */
    printf("after:    FR=0x%03x tx_done=%s rx=%s byte=%s\n", fr,
           t_tx ? "yes" : "NO", t_rx ? "yes" : "NO",
           got == 0xFFFFFFFFu ? "none" : ((got & 0xFFu) == 0xA5u ? "0xA5 (match)" : "MISMATCH"));
    if (t_tx && t_rx) {
        printf("RESULT: CLOCKED  (1 frame = 10 bits: TX drained after %.1f us, RX after %.1f us; "
               "86.8 us expected at 115200 if UARTCLK = 48 MHz)\n", t_tx / 1e3, t_rx / 1e3);
    } else {
        printf("RESULT: NOT CLOCKED (no bit time elapsed in 200 ms: UARTCLK is not running)\n");
    }
    wr(CR, 0u);
    wr(LCRH, 0u);
    wr(ICR, 0x7FFu);
    wr(IMSC, 0u);
    printf("quiesced: FR=0x%03x CR=0x%04x IMSC=0x%03x\n", rd(FR), rd(CR), rd(IMSC));
    munmap_device_memory((void *)r, 0x1000);
    return (t_tx && t_rx) ? 0 : 3;
}
