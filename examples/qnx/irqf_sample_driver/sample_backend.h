/*
 * sample_backend.h - the device behind irqf-sample-driver.
 *
 * The sample driver is written once against this interface. A backend owns
 * the device and its interrupt (or, for the synthetic backend, a simulated
 * one) and delivers every interrupt as a pulse (coid, prio, code) with the
 * line left MASKED, exactly as QNX InterruptAttachEvent() does.
 *
 * Backends in this repository:
 *   sample_backend_synth.c  (examples/, generic)   SYNTHETIC event source:
 *       a software device model and a software "line". No hardware interrupt
 *       is involved. Default build.
 *   adapters/rpi4_pl011/sample_backend_pl011.c     HARDWARE: an ARM PL011
 *       UART and its real interrupt (Raspberry Pi 4 reference adapter only).
 *
 * Threading: open, mask, unmask, source_off, source_on, probe, service,
 * delivered, command and close are called only by the driver's event thread. status may be called from
 * the resource-manager thread (shadow values only, no register access).
 * quiesce must be async-signal-safe (fatal-signal handler).
 */
#ifndef SAMPLE_BACKEND_H
#define SAMPLE_BACKEND_H

#include <stddef.h>

typedef struct {
    const char *name;        /* "synthetic", "pl011" */
    const char *source;      /* how events are produced, printed in the status */
    int  (*open)(void **ctx, const char *args, int coid, int prio, int code, char *err, size_t errn);
    int  (*mask)(void *ctx);        /* idempotent; 0 / -1 */
    int  (*unmask)(void *ctx);      /* idempotent; 0 / -1 */
    int  (*source_off)(void *ctx);
    int  (*source_on)(void *ctx);
    int  (*probe)(void *ctx);       /* 1 healthy, 0 failed, -1 could not run */
    int  (*service)(void *ctx);     /* IRQF_SVC_RES_*, -1 could not run */
    void (*delivered)(void *ctx);   /* an interrupt pulse arrived: the line is masked now */
    int  (*command)(void *ctx, const char *cmd);   /* 0 done, 1 not a backend command, -1 invalid */
    int  (*status)(void *ctx, char *buf, size_t n);
    void (*quiesce)(void *ctx);     /* may be NULL */
    void (*close)(void *ctx);
} sample_backend_t;

extern const sample_backend_t sample_backend;

#endif
