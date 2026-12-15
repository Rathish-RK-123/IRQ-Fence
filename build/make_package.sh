#!/bin/sh
# make_package.sh - assemble the GENERIC IRQ-Fence deployment package from an
# existing out/fw build (sh build/build_framework.sh first). Hardware-free:
# nothing from adapters/ is packaged. Output (never committed):
#   out/pkg/irqf-fw-$VER/          the installable tree (copy or untar to a prefix)
#   out/pkg/irqf-fw-$VER.tar       the same tree as one archive
#   SHA256SUMS inside the tree     (if sha256sum or openssl is available)
# Layout:
#   bin/      irqf-svcd irqf-svcctl irqf-caps irqf-sample-driver irqf-test-rdi
#   lib/      libirqf_client.a libirqf_client.so.2 libirqf_client.so -> .so.2
#   include/irqf/  irqf_api.h irqf_client.h irqf_names.h   (the public API)
#   etc/      irqf-svcd.conf.example
#   sbin/     irqf-start.sh irqf-stop.sh irqf-release.sh irqf-boot.sh
#   share/irqf/examples/irqf_sample_driver/   sources + Makefile (builds from the package)
#   share/irqf/doc/   install, integration, API reference, readiness, limitations
set -e
VER=${IRQF_PKG_VERSION:-api2}
OUT=${IRQF_FW_OUT:-out/fw}
P=out/pkg/irqf-fw-$VER
for f in irqf-svcd irqf-svcctl irqf-caps irqf-sample-driver irqf-test-rdi libirqf_client.a libirqf_client.so.2; do
    [ -f "$OUT/$f" ] || { echo "make_package: $OUT/$f missing: run sh build/build_framework.sh first" >&2; exit 2; }
done
rm -rf "$P" "$P.tar"
mkdir -p "$P/bin" "$P/lib" "$P/include/irqf" "$P/etc" "$P/sbin" "$P/share/irqf/examples/irqf_sample_driver" "$P/share/irqf/doc"
for f in irqf-svcd irqf-svcctl irqf-caps irqf-sample-driver irqf-test-rdi; do
    cp "$OUT/$f" "$P/bin/$f"
done
cp "$OUT/libirqf_client.a" "$OUT/libirqf_client.so.2" "$P/lib/"
ln -s libirqf_client.so.2 "$P/lib/libirqf_client.so"
cp include/irqf/irqf_api.h include/irqf/irqf_client.h include/irqf/irqf_names.h "$P/include/irqf/"
cp deploy/generic/etc/irqf-svcd.conf.example "$P/etc/"
cp deploy/generic/sbin/irqf-start.sh deploy/generic/sbin/irqf-stop.sh deploy/generic/sbin/irqf-release.sh \
   deploy/generic/sbin/irqf-boot.sh "$P/sbin/"
chmod 755 "$P/sbin/"*.sh
cp examples/qnx/irqf_sample_driver/irqf_sample_driver.c examples/qnx/irqf_sample_driver/sample_backend.h \
   examples/qnx/irqf_sample_driver/sample_backend_synth.c examples/qnx/irqf_sample_driver/Makefile \
   examples/qnx/irqf_sample_driver/README.md "$P/share/irqf/examples/irqf_sample_driver/"
cp deploy/generic/INSTALL.md docs/REAL_DRIVER_INTEGRATION.md docs/DRIVER_API_REFERENCE.md \
   docs/PRODUCTION_READINESS.md docs/KNOWN_LIMITATIONS.md "$P/share/irqf/doc/"
# the package must not carry hardware-specific code (comments may name the
# optional adapter; addresses, register macros and device mapping may not appear)
if grep -l -E 'fe201|FE201|bcm2711|BCM2711|PL011_|pl011\.h|mmap_device_memory' "$P/include/irqf/"* "$P/share/irqf/examples/irqf_sample_driver/"*.[ch] 2>/dev/null; then
    echo "make_package: hardware-specific text in the generic package" >&2
    exit 1
fi
(
    cd "$P"
    if command -v sha256sum > /dev/null 2>&1; then
        find . -type f ! -name SHA256SUMS | sort | xargs sha256sum > SHA256SUMS
    elif command -v openssl > /dev/null 2>&1; then
        find . -type f ! -name SHA256SUMS | sort | while read -r f; do
            echo "$(openssl dgst -sha256 -r "$f" | cut -d' ' -f1)  $f"
        done > SHA256SUMS
    fi
)
(cd out/pkg && tar -cf "irqf-fw-$VER.tar" "irqf-fw-$VER")
echo "make_package: $P ($(find "$P" -type f | wc -l | tr -d ' ') files) and $P.tar"
