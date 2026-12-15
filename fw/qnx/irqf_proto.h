/*
 * irqf_proto.h - wire protocol between the client library and irqf-svcd
 * (QNX message passing over a name_attach() channel).
 *
 * Every request starts with irqf_msg_hdr_t; type IRQF_MSG_TYPE lies above
 * _IO_MAX, so it can never be mistaken for a resource-manager message. Every
 * reply starts with irqf_msg_rep_t. Messages are synchronous (MsgSend): the
 * server's single receive thread serialises all requests, which is the
 * concurrency contract of core/irqf_registry.h. Client threads may share one
 * connection; the server inherits the client's priority (QNX default).
 */
#ifndef IRQF_PROTO_H
#define IRQF_PROTO_H

#include <stdint.h>
#include <sys/siginfo.h>
#include "../../include/irqf/irqf_api.h"

#define IRQF_MSG_TYPE   0x4951u
#define IRQF_SVC_DEFAULT_NAME "irqf/svc"

enum {
    IRQF_OP_INFO = 1, IRQF_OP_REGISTER, IRQF_OP_UNREGISTER, IRQF_OP_EVENT,
    IRQF_OP_SERVICE_DONE, IRQF_OP_PROBE_DONE, IRQF_OP_FAULT, IRQF_OP_HEALTH,
    IRQF_OP_QUARANTINE, IRQF_OP_RECOVER, IRQF_OP_POLL, IRQF_OP_TELE,
    IRQF_OP_LOOKUP, IRQF_OP_NOTIFY, IRQF_OP_LIST,
    /* API 2 */
    IRQF_OP_HEARTBEAT, IRQF_OP_DIRECTIVE_FAILED, IRQF_OP_HISTORY
};

typedef struct {
    uint16_t type;      /* IRQF_MSG_TYPE */
    uint16_t op;        /* IRQF_OP_* */
    uint32_t handle;
    uint64_t a;         /* SERVICE_DONE: duration ns */
    uint32_t b;         /* SERVICE_DONE: result; PROBE_DONE: ok; FAULT: kind; HEALTH: health;
                           DIRECTIVE_FAILED: directive bits */
    uint32_t c;         /* FAULT/QUARANTINE: latch; HEALTH, DIRECTIVE_FAILED: code */
} irqf_msg_hdr_t;

typedef struct {
    int32_t  status;    /* IRQF_OK or IRQF_E_* */
    uint32_t directives;
    uint32_t pending;   /* queued asynchronous directive sets */
    uint32_t count;     /* LIST: entries that follow */
} irqf_msg_rep_t;

/* REGISTER: hdr + irqf_reg_req_t  -> rep + irqf_reg_rep_t
 * TELE:     hdr                   -> rep + irqf_reg_tele_t
 * LOOKUP:   hdr + name[IRQF_NAME_MAX] -> rep (directives = handle)
 * INFO:     hdr                   -> rep + irqf_svc_info_t
 * NOTIFY:   hdr + struct sigevent (registered with MsgRegisterEvent) -> rep
 * LIST:     hdr                   -> rep + count * irqf_reg_tele_t
 * HISTORY:  hdr                   -> rep + count * irqf_hist_t (oldest first) */
typedef struct { irqf_msg_hdr_t h; irqf_reg_req_t req; } irqf_msg_register_t;
typedef struct { irqf_msg_hdr_t h; char name[IRQF_NAME_MAX]; } irqf_msg_lookup_t;
typedef struct { irqf_msg_hdr_t h; struct sigevent ev; } irqf_msg_notify_t;

#endif
