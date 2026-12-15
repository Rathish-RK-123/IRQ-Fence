/* irqf_state_index.c - see irqf_state_index.h. POSIX file I/O only. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../telemetry/irqf_record.h"
#include "irqf_state_index.h"

#define IDX_FILE  "irqf.index"
#define IDX_MAGIC "IRQF-STATE-INDEX 1\n"

static void path_of(const irqf_sidx_t *x, const char *leaf, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", x->dir, leaf);
}

static bool name_ok(const char *s)
{
    size_t l = strlen(s);
    if (l == 0u || l >= IRQF_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < l; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '.' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool irqf_sidx_has(const irqf_sidx_t *x, const char *name)
{
    for (uint32_t i = 0; i < x->n; i++) {
        if (strcmp(x->names[i], name) == 0) {
            return true;
        }
    }
    return false;
}

static bool add_mem(irqf_sidx_t *x, const char *name)
{
    if (irqf_sidx_has(x, name)) {
        return true;
    }
    if (x->n >= IRQF_SIDX_MAX || !name_ok(name)) {
        return false;
    }
    snprintf(x->names[x->n++], IRQF_NAME_MAX, "%s", name);
    return true;
}

bool irqf_sidx_write(const irqf_sidx_t *x)
{
    static char buf[IRQF_SIDX_MAX * (IRQF_NAME_MAX + 1u) + 96u];
    size_t k = (size_t)snprintf(buf, sizeof buf, "%sSTATUS %s\n", IDX_MAGIC,
                                x->status == IRQF_SIDX_LOST ? "LOST" : "OK");
    for (uint32_t i = 0; i < x->n; i++) {
        k += (size_t)snprintf(buf + k, sizeof buf - k, "%s\n", x->names[i]);
    }
    uint16_t crc = irqf_crc16(buf, k);
    k += (size_t)snprintf(buf + k, sizeof buf - k, "END %u %04x\n", x->n, crc);
    char p[256], tmp[264];
    path_of(x, IDX_FILE, p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    bool ok = write(fd, buf, k) == (ssize_t)k && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, p) != 0) {
        (void)unlink(tmp);
        return false;
    }
    int dfd = open(x->dir, O_RDONLY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        (void)close(dfd);
    }
    return true;
}

bool irqf_sidx_add(irqf_sidx_t *x, const char *name)
{
    if (irqf_sidx_has(x, name)) {
        return true;
    }
    return add_mem(x, name) && irqf_sidx_write(x);
}

/* 1 = valid, 0 = absent, -1 = corrupt */
static int read_index(irqf_sidx_t *x)
{
    char p[256];
    path_of(x, IDX_FILE, p, sizeof p);
    FILE *f = fopen(p, "r");
    if (f == NULL) {
        return errno == ENOENT ? 0 : -1;
    }
    static char buf[IRQF_SIDX_MAX * (IRQF_NAME_MAX + 1u) + 160u];
    size_t n = fread(buf, 1, sizeof buf - 1u, f);
    fclose(f);
    buf[n] = '\0';
    size_t ml = strlen(IDX_MAGIC);
    if (n < ml || memcmp(buf, IDX_MAGIC, ml) != 0) {
        return -1;
    }
    char *end = strstr(buf, "\nEND ");
    if (end == NULL) {
        return -1;
    }
    end++;                                   /* at "END" */
    unsigned cnt = 0u, crc = 0u;
    if (sscanf(end, "END %u %4x", &cnt, &crc) != 2 || crc != irqf_crc16(buf, (size_t)(end - buf))) {
        return -1;
    }
    char *s = buf + ml;
    if (strncmp(s, "STATUS OK\n", 10) == 0) {
        x->status = IRQF_SIDX_OK;
        s += 10;
    } else if (strncmp(s, "STATUS LOST\n", 12) == 0) {
        x->status = IRQF_SIDX_LOST;
        s += 12;
    } else {
        return -1;
    }
    x->n = 0u;
    while (s < end) {
        char *nl = strchr(s, '\n');
        if (nl == NULL || nl >= end) {
            return -1;
        }
        *nl = '\0';
        if (!add_mem(x, s)) {
            return -1;
        }
        s = nl + 1;
    }
    return x->n == cnt ? 1 : -1;
}

/* Names of the *.rec files present (valid or not: a record file proves a name). */
static uint32_t scan_records(irqf_sidx_t *x)
{
    uint32_t found = 0u;
    DIR *d = opendir(x->dir);
    if (d == NULL) {
        return 0u;
    }
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        size_t l = strlen(e->d_name);
        if (l > 4u && strcmp(e->d_name + l - 4u, ".rec") == 0 && l - 4u < IRQF_NAME_MAX) {
            char nm[IRQF_NAME_MAX];
            memcpy(nm, e->d_name, l - 4u);
            nm[l - 4u] = '\0';
            found += add_mem(x, nm) ? 1u : 0u;
        }
    }
    closedir(d);
    return found;
}

bool irqf_sidx_load(irqf_sidx_t *x, const char *dir, bool strict, char *msg, size_t msgn)
{
    memset(x, 0, sizeof *x);
    snprintf(x->dir, sizeof x->dir, "%s", dir);
    msg[0] = '\0';
    int r = read_index(x);
    uint32_t recs;
    if (r == 1) {
        (void)scan_records(x);                 /* records written before the index knew them */
        if (x->status == IRQF_SIDX_LOST) {
            snprintf(msg, msgn, "state index: state has been IN DOUBT since an earlier start; registrations "
                     "without a valid record start LATCHED until 'irqf-svcd -I'");
        }
    } else if (r == -1) {
        x->n = 0u;
        recs = scan_records(x);
        x->status = IRQF_SIDX_LOST;
        x->rebuilt = true;
        snprintf(msg, msgn, "state index CORRUPT: rebuilt from %u record file(s); registrations without a "
                 "valid record start LATCHED (fail-safe) until 'irqf-svcd -I'", recs);
    } else {
        recs = scan_records(x);
        x->rebuilt = recs > 0u;
        if (strict) {
            x->status = IRQF_SIDX_LOST;
            snprintf(msg, msgn, "STRICT state: no state index in %s (state lost?), %u record file(s) found: "
                     "registrations without a valid record start LATCHED (fail-safe) until 'irqf-svcd -I'",
                     dir, recs);
        } else if (recs > 0u) {
            x->status = IRQF_SIDX_OK;
            snprintf(msg, msgn, "state index absent: rebuilt from %u record file(s)", recs);
        } else {
            x->status = IRQF_SIDX_OK;
            snprintf(msg, msgn, "new state directory: empty index created");
        }
    }
    if (!irqf_sidx_write(x)) {
        snprintf(msg, msgn, "cannot write the state index in %s: %s", dir, strerror(errno));
        return false;
    }
    return true;
}
