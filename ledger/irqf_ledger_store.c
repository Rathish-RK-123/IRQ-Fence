/* irqf_ledger_store.c - see irqf_ledger_store.h */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "irqf_ledger_store.h"

_Static_assert(IRQF_LSTORE_SIZE == 48u + 32u + 1536u + 4u, "record size changed: bump the version");

const char *irqf_lstore_st_name(irqf_lstore_st_t st)
{
    switch (st) {
    case IRQF_LS_OK:         return "ok";
    case IRQF_LS_ABSENT:     return "absent";
    case IRQF_LS_SHORT:      return "truncated";
    case IRQF_LS_BADMAGIC:   return "bad-magic";
    case IRQF_LS_BADVERSION: return "bad-version";
    case IRQF_LS_BADCRC:     return "bad-crc";
    case IRQF_LS_INVALID:    return "invalid-contents";
    case IRQF_LS_IOERR:      return "io-error";
    default:                 return "?";
    }
}

/* CRC-32/ISO-HDLC (poly 0xEDB88320 reflected, init and xorout 0xFFFFFFFF),
 * bitwise: no shared table to initialise (same reasoning as DD-25). */
uint32_t irqf_crc32(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0u; i < len; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static void put16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; i++) { b[i] = (uint8_t)(v >> (8 * i)); } }
static void put64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; i++) { b[i] = (uint8_t)(v >> (8 * i)); } }
static uint16_t get16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }
static uint32_t get32(const uint8_t *b)
{
    uint32_t v = 0u;
    for (int i = 3; i >= 0; i--) { v = (v << 8) | b[i]; }
    return v;
}
static uint64_t get64(const uint8_t *b)
{
    uint64_t v = 0u;
    for (int i = 7; i >= 0; i--) { v = (v << 8) | b[i]; }
    return v;
}

size_t irqf_lstore_encode(const irqf_ledger_t *l, uint64_t seq, uint64_t boot_id,
                          uint8_t *buf, size_t len)
{
    if (len < IRQF_LSTORE_SIZE) {
        return 0u;
    }
    memset(buf, 0, IRQF_LSTORE_SIZE);
    put32(buf + 0, IRQF_LSTORE_MAGIC);
    put16(buf + 4, (uint16_t)IRQF_LSTORE_VERSION);
    put16(buf + 6, (uint16_t)IRQF_LSTORE_HDR);
    put32(buf + 8, (uint32_t)IRQF_LSTORE_SIZE);
    put32(buf + 12, (uint32_t)IRQF_LEDGER_MAX_ENTRIES);
    put64(buf + 16, seq);
    put64(buf + 24, boot_id);
    put32(buf + 32, l->ncpu);
    put32(buf + 36, l->next_id);
    /* 40..47 reserved, zero */
    uint8_t *p = buf + IRQF_LSTORE_HDR;
    for (unsigned i = 0u; i < IRQF_LEDGER_MAX_CPUS; i++, p += 4) {
        put32(p, i < l->ncpu ? l->cap_ppm[i] : 0u);
    }
    for (unsigned i = 0u; i < IRQF_LEDGER_MAX_ENTRIES; i++, p += IRQF_LSTORE_ENTRY) {
        const irqf_ledger_entry_t *e = &l->e[i];
        if (!e->used) {
            continue;                     /* free slots are all zero */
        }
        p[0] = 1u;
        p[1] = (uint8_t)e->cls;
        put32(p + 4, e->id);
        put32(p + 8, e->cpu);
        put32(p + 12, (uint32_t)e->owner_pid);
        put64(p + 16, e->cost_ns);
        put64(p + 24, e->tau_ns);
        put64(p + 32, e->tau_min_ns);
        put64(p + 40, e->tau_max_ns);
    }
    put32(p, irqf_crc32(buf, (size_t)(p - buf)));
    return IRQF_LSTORE_SIZE;
}

static int all_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

irqf_lstore_st_t irqf_lstore_decode(const uint8_t *buf, size_t len, irqf_ledger_t *out,
                                    uint64_t *seq, uint64_t *boot_id)
{
    if (len < 8u) {
        return IRQF_LS_SHORT;
    }
    if (get32(buf) != IRQF_LSTORE_MAGIC) {
        return IRQF_LS_BADMAGIC;
    }
    if (get16(buf + 4) != IRQF_LSTORE_VERSION) {
        return IRQF_LS_BADVERSION;
    }
    if (len != IRQF_LSTORE_SIZE || get16(buf + 6) != IRQF_LSTORE_HDR ||
        get32(buf + 8) != IRQF_LSTORE_SIZE) {
        return IRQF_LS_SHORT;
    }
    if (irqf_crc32(buf, IRQF_LSTORE_SIZE - 4u) != get32(buf + IRQF_LSTORE_SIZE - 4u)) {
        return IRQF_LS_BADCRC;
    }
    /* CRC is good: now check every invariant, so a bug that wrote a bad but
     * well-formed record cannot inject impossible state. */
    irqf_ledger_t l;
    memset(&l, 0, sizeof l);
    l.ncpu = get32(buf + 32);
    l.next_id = get32(buf + 36);
    if (get32(buf + 12) != IRQF_LEDGER_MAX_ENTRIES || l.ncpu == 0u ||
        l.ncpu > IRQF_LEDGER_MAX_CPUS || !all_zero(buf + 40, 8u)) {
        return IRQF_LS_INVALID;
    }
    const uint8_t *p = buf + IRQF_LSTORE_HDR;
    for (unsigned i = 0u; i < IRQF_LEDGER_MAX_CPUS; i++, p += 4) {
        uint32_t cap = get32(p);
        if ((i < l.ncpu && (cap == 0u || cap > 1000000u)) || (i >= l.ncpu && cap != 0u)) {
            return IRQF_LS_INVALID;
        }
        l.cap_ppm[i] = cap;
    }
    for (unsigned i = 0u; i < IRQF_LEDGER_MAX_ENTRIES; i++, p += IRQF_LSTORE_ENTRY) {
        if (p[0] == 0u) {
            if (!all_zero(p, IRQF_LSTORE_ENTRY)) {
                return IRQF_LS_INVALID;
            }
            continue;
        }
        irqf_ledger_entry_t *e = &l.e[i];
        e->used = true;
        e->id = get32(p + 4);
        e->cpu = get32(p + 8);
        e->owner_pid = (int32_t)get32(p + 12);
        e->cost_ns = get64(p + 16);
        e->tau_ns = get64(p + 24);
        e->tau_min_ns = get64(p + 32);
        e->tau_max_ns = get64(p + 40);
        if (p[0] != 1u || p[1] > (uint8_t)IRQF_CLASS_C || get16(p + 2) != 0u || e->id == 0u ||
            e->cpu >= l.ncpu || e->owner_pid < 0 || e->cost_ns == 0u ||
            e->cost_ns > IRQF_LEDGER_MAX_NS || e->tau_min_ns == 0u ||
            e->tau_min_ns > e->tau_ns || e->tau_ns > e->tau_max_ns ||
            e->tau_max_ns > IRQF_LEDGER_MAX_NS) {
            return IRQF_LS_INVALID;
        }
        e->cls = (irqf_class_t)p[1];
        for (unsigned j = 0u; j < i; j++) {
            if (l.e[j].used && l.e[j].id == e->id) {
                return IRQF_LS_INVALID;   /* duplicate id */
            }
        }
    }
    *out = l;
    *seq = get64(buf + 16);
    *boot_id = get64(buf + 24);
    return IRQF_LS_OK;
}

static int write_all(int fd, const uint8_t *b, size_t n)
{
    while (n != 0u) {
        ssize_t w = write(fd, b, n);
        if (w < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        b += (size_t)w;
        n -= (size_t)w;
    }
    return 0;
}

int irqf_lstore_save(const char *dir, const irqf_ledger_t *l, uint64_t seq, uint64_t boot_id)
{
    uint8_t buf[IRQF_LSTORE_SIZE];
    char path[256], tmp[264];
    if (irqf_lstore_encode(l, seq, boot_id, buf, sizeof buf) != IRQF_LSTORE_SIZE) {
        errno = EINVAL;
        return -1;
    }
    int n = snprintf(path, sizeof path, "%s/ledger.%c", dir, (seq & 1u) ? 'B' : 'A');
    if (n <= 0 || (size_t)n >= sizeof path ||
        snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return -1;
    }
    if (write_all(fd, buf, sizeof buf) != 0 || fsync(fd) != 0) {
        int e = errno;
        (void)close(fd);
        (void)unlink(tmp);
        errno = e;
        return -1;
    }
    if (close(fd) != 0 || rename(tmp, path) != 0) {
        return -1;
    }
    /* make the rename itself durable */
    int dfd = open(dir, O_RDONLY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        (void)close(dfd);
    }
    return 0;
}

static irqf_lstore_st_t load_one(const char *path, irqf_ledger_t *out, uint64_t *seq, uint64_t *boot)
{
    uint8_t buf[IRQF_LSTORE_SIZE + 1u];      /* +1 detects an over-long file */
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return (errno == ENOENT) ? IRQF_LS_ABSENT : IRQF_LS_IOERR;
    }
    size_t got = 0u;
    for (;;) {
        ssize_t r = read(fd, buf + got, sizeof buf - got);
        if (r < 0 && errno == EINTR) {
            continue;
        }
        if (r < 0) {
            (void)close(fd);
            return IRQF_LS_IOERR;
        }
        if (r == 0 || got + (size_t)r == sizeof buf) {
            got += (size_t)r;
            break;
        }
        got += (size_t)r;
    }
    (void)close(fd);
    return irqf_lstore_decode(buf, got, out, seq, boot);
}

irqf_lstore_st_t irqf_lstore_load(const char *dir, irqf_ledger_t *out, uint64_t *seq,
                                  uint64_t *boot_id, irqf_lstore_report_t *rep)
{
    irqf_ledger_t l[2];
    uint64_t s[2] = {0u, 0u}, b[2] = {0u, 0u};
    irqf_lstore_report_t r;
    for (int i = 0; i < 2; i++) {
        char path[256];
        (void)snprintf(path, sizeof path, "%s/ledger.%c", dir, i ? 'B' : 'A');
        r.st[i] = load_one(path, &l[i], &s[i], &b[i]);
        r.seq[i] = (r.st[i] == IRQF_LS_OK) ? s[i] : 0u;
    }
    if (r.st[0] == IRQF_LS_OK && (r.st[1] != IRQF_LS_OK || s[0] > s[1])) {
        r.chosen = 0;
    } else if (r.st[1] == IRQF_LS_OK) {
        r.chosen = 1;
    } else {
        r.chosen = -1;
    }
    if (rep != NULL) {
        *rep = r;
    }
    if (r.chosen < 0) {
        if (r.st[0] == IRQF_LS_ABSENT && r.st[1] == IRQF_LS_ABSENT) {
            return IRQF_LS_ABSENT;
        }
        return (r.st[0] != IRQF_LS_ABSENT) ? r.st[0] : r.st[1];
    }
    *out = l[r.chosen];
    *seq = s[r.chosen];
    *boot_id = b[r.chosen];
    return IRQF_LS_OK;
}
