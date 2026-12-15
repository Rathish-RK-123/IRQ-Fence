#!/bin/sh
# build_portable.sh - build and run the PORTABLE governance core on its own:
# strict ISO C11 (-std=c11 -pedantic-errors), WITHOUT -D_QNX_SOURCE, no QNX,
# POSIX, BSP or adapter source. Proves acceptance criteria 1-2 mechanically:
#   1. include audit: the portable sources include only ISO C headers
#   2. compile + link the core with the mock device and tests/test_framework.c
#   3. run the portable tests
# Usage (any C11 compiler; verified with the QNX 8.0 target's own clang):
#   sh build/build_portable.sh            # writes out/portable only
set -e
CC=${CC:-cc}
OUT=out/portable
mkdir -p "$OUT"
PORTABLE="core/irqf_bucket.c core/irqf_fsm.c core/irqf_gov.c core/irqf_registry.c core/irqf_config.c \
core/irqf_ring.c core/irqf_stats.c telemetry/irqf_record.c telemetry/irqf_tele.c \
ledger/irqf_ledger.c ledger/irqf_ledger_proto.c supervisor/irqf_sup_fsm.c adapters/mock/irqf_mock_dev.c"
HDRS="core/*.h telemetry/irqf_record.h telemetry/irqf_tele.h ledger/irqf_ledger.h ledger/irqf_ledger_proto.h \
supervisor/irqf_sup.h adapters/mock/irqf_mock_dev.h include/irqf/irqf_api.h"
ISO='assert|complex|ctype|errno|fenv|float|inttypes|iso646|limits|locale|math|setjmp|signal|stdalign|stdarg|stdatomic|stdbool|stddef|stdint|stdio|stdlib|stdnoreturn|string|tgmath|threads|time|uchar|wchar|wctype'
echo "# $(uname -a)"
echo "# $($CC --version | head -1)"
echo "== include audit (only ISO C headers allowed)"
BAD=$(grep -h '^#include <' $PORTABLE $HDRS tests/test_framework.c | grep -v -E "<($ISO)\.h>" || true)
if [ -n "$BAD" ]; then echo "NON-ISO INCLUDES:"; echo "$BAD"; echo PORTABLE_AUDIT_FAILED; exit 1; fi
echo "only ISO C headers: ok"
# code lines only (comment lines may name the adapters they are independent of)
set +e
BADL=$(for f in $PORTABLE $HDRS tests/test_framework.c; do
  sed -e 's|/\*.*\*/||g' "$f" | grep -v -E '^[[:space:]]*(/\*|\*|//)' | sed -e 's|/\*.*||' |
    grep -q -i -E 'pl011|bcm2711|0xfe2|mmap_device|Interrupt(Attach|Mask|Unmask)|_NTO_|neutrino|ThreadCtl' && echo "$f"; done)
set -e
if [ -n "$BADL" ]; then echo "PLATFORM TOKENS IN CODE: $BADL"; echo PORTABLE_AUDIT_FAILED; exit 1; fi
echo "no platform token in any code line: ok"
CFLAGS="-std=c11 -pedantic-errors -O2 -g -Wall -Wextra -Wshadow -Werror"
echo "== compile (CFLAGS=$CFLAGS, no _QNX_SOURCE)"
set -x
$CC $CFLAGS -o $OUT/irqf-test-fw $PORTABLE tests/test_framework.c
$CC $CFLAGS -c -o $OUT/core_check.o core/irqf_registry.c
set +x
echo "== portable tests"
$OUT/irqf-test-fw
