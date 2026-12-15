/*
 * pl011_peek.c - READ-ONLY inspection of one BCM2711 PL011 register block.
 * Reads only side-effect-free registers, one at a time, printing before each
 * read so a fault can be attributed to a specific access. Never reads DR
 * (which pops the RX FIFO) and never writes. Needs PROCMGR_AID_MEM_PHYS.
 *
 *   pl011-peek <hex base> [offset ...]      default offsets: FR CR IMSC RIS IBRD FBRD LCRH IFLS
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

int main(int argc, char **argv)
{
    static const unsigned defoffs[] = {0x18, 0x30, 0x38, 0x3C, 0x24, 0x28, 0x2C, 0x34};
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: pl011-peek <hex base> [hex offset ...]\n");
        return 2;
    }
    uint64_t base = strtoull(argv[1], NULL, 16);
    if (base != 0xFE201000ull && base != 0xFE201400ull && base != 0xFE201600ull &&
        base != 0xFE201800ull && base != 0xFE201A00ull) {
        fprintf(stderr, "refusing: not a BCM2711 PL011 base\n");
        return 2;
    }
    volatile uint32_t *r = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_NOCACHE, 0,
                                              base & ~0xFFFull);
    if (r == MAP_FAILED) {
        perror("mmap_device_memory");
        return 1;
    }
    volatile uint32_t *p = r + ((base & 0xFFFull) / 4u);
    int n = argc > 2 ? argc - 2 : (int)(sizeof defoffs / sizeof defoffs[0]);
    for (int i = 0; i < n; i++) {
        unsigned off = argc > 2 ? (unsigned)strtoul(argv[i + 2], NULL, 16) : defoffs[i];
        /* BCM2711 PL011 blocks are 0x200 apart: never leave the block (the
         * generic PrimeCell ID registers at +0xFE0 are NOT inside it). */
        if (off == 0u || off > 0x1FCu || (off & 3u)) {
            printf("skip 0x%03x\n", off);   /* never DR, never out of block */
            continue;
        }
        printf("0x%llx+0x%03x = ", (unsigned long long)base, off);
        uint32_t v = p[off / 4u];
        printf("0x%08x\n", v);
    }
    munmap_device_memory((void *)r, 0x1000);
    return 0;
}
