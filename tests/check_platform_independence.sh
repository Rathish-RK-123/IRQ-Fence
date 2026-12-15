#!/bin/sh
# check_platform_independence.sh - acceptance check: the generic framework has
# no Raspberry Pi / BCM2711 / PL011 / device-memory dependency.
#   sh tests/check_platform_independence.sh        (from the source root; POSIX sh)
# 1. code lines (comments stripped) of every generic source contain no
#    hardware token
# 2. no generic source includes anything under adapters/ except adapters/mock
# 3. no generic build script names a file under adapters/rpi4_pl011
# 4. if out/fw exists: no generic binary or library defines/uses a PL011 or
#    mmap_device_memory symbol
# Comments may name the reference adapter; that is documentation, not a dependency.
GEN="core include fw adapters/mock telemetry ledger supervisor guard qnx tools tests/qnx tests/test_framework.c"
TOK='pl011|bcm27|bcm28|0xfe2|fe201|raspberry|rpi4|mmap_device_memory|serminiuart'
fail=0
echo "== 1. hardware tokens in code lines of generic sources"
for f in $(find $GEN -type f \( -name '*.c' -o -name '*.h' \)); do
  hits=$(sed -e 's|/\*.*\*/||g' -e 's|//.*$||' "$f" | grep -v -E '^[[:space:]]*(/\*|\*)' | grep -n -i -E "$TOK")
  if [ -n "$hits" ]; then echo "  $f: $hits"; fail=1; fi
done
[ $fail -eq 0 ] && echo "  none"
echo "== 2. includes of adapter code from generic sources"
inc=$(grep -n -E '#include ".*adapters/' $(find $GEN -type f \( -name '*.c' -o -name '*.h' \)) | grep -v 'adapters/mock/')
if [ -n "$inc" ]; then echo "$inc"; fail=1; else echo "  none (only adapters/mock, the software device)"; fi
echo "== 3. generic build scripts naming the Pi adapter"
b=$(grep -n 'rpi4_pl011' build/build_portable.sh build/build_framework.sh | grep -v -E '^[^:]+:[0-9]+:[[:space:]]*#')
if [ -n "$b" ]; then echo "$b"; fail=1; else echo "  none"; fi
echo "== 4. symbols of the generic build (out/fw)"
if [ -d out/fw ] && command -v nm > /dev/null; then
  s=0
  for x in out/fw/irqf-* out/fw/*.a; do
    if nm "$x" 2>/dev/null | grep -q -i -E 'pl011|mmap_device_memory'; then echo "  $x"; s=1; fail=1; fi
  done
  [ $s -eq 0 ] && echo "  none in $(ls out/fw/irqf-* out/fw/*.a | wc -l) binaries/libraries"
else
  echo "  SKIPPED (no out/fw or no nm): build with build/build_framework.sh first"
fi
[ $fail -eq 0 ] && echo "PLATFORM_INDEPENDENT" || echo "PLATFORM_DEPENDENCY_FOUND"
exit $fail
