/* irqf_mirror.c - see irqf_mirror.h. POSIX only (QNX, Linux); not built on Windows. */
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "irqf_mirror.h"

static bool write_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0u) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        p += n;
        len -= (size_t)n;
    }
    return true;
}

bool irqf_mirror_save(const char *path, const irqf_rec_t *r)
{
    char tmp[512];
    char dir[512];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) {
        return false;
    }
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return false;
    }
    bool ok = write_all(fd, r, sizeof *r) && fsync(fd) == 0;
    ok = (close(fd) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return false;
    }
    /* make the rename itself durable */
    (void)snprintf(dir, sizeof dir, "%s", path);
    int dfd = open(dirname(dir), O_RDONLY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        (void)close(dfd);
    }
    return true;
}

irqf_mirror_st_t irqf_mirror_read(const char *path, irqf_rec_t *r)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return errno == ENOENT ? IRQF_MIRROR_ABSENT : IRQF_MIRROR_CORRUPT;
    }
    ssize_t n = read(fd, r, sizeof *r);
    (void)close(fd);
    return (n == (ssize_t)sizeof *r && irqf_rec_valid(r)) ? IRQF_MIRROR_OK : IRQF_MIRROR_CORRUPT;
}

bool irqf_mirror_load(const char *path, irqf_rec_t *r)
{
    return irqf_mirror_read(path, r) == IRQF_MIRROR_OK;
}
