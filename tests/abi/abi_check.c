/*
 * abi_check.c - compile-only check that a target lays out the public API and
 * wire-protocol structures exactly as the reference target does (see
 * abi_dump.c). Compiled with -I out/abi by tests/check_cross_compile.sh.
 */
#include <stdalign.h>
#include <stddef.h>
#include "../../fw/qnx/irqf_proto.h"
#include "../../include/irqf/irqf_api.h"
#include "abi_expected.h"

int irqf_abi_check_unit(void);
int irqf_abi_check_unit(void) { return 0; }
