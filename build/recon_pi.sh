#!/bin/sh
# recon_pi.sh - READ-ONLY reconnaissance of the QNX target. Changes nothing.
# Run from Windows (after SSH key access works):
#   ssh -m hmac-sha2-512 qnxuser@$IRQF_PI_HOST   (see build/pi_target.conf; currently <PI_ADDRESS>) 'sh -s' < build/recon_pi.sh > evidence/pi/recon_<date>.txt
# or paste into an interactive SSH session and copy the output back.
echo "### date";             date
echo "### uname -a";         uname -a
echo "### id";               id
echo "### pidin info";       pidin info 2>&1
echo "### pidin irqs";       pidin irqs 2>&1
echo "### pidin -f an";      pidin -f an 2>&1
echo "### pidin arg (serial/console drivers)"; pidin arg 2>&1 | grep -i -E 'devc|ser|pl011|mini|console'
echo "### ls /dev";          ls /dev 2>&1
echo "### ls -l /dev/ser*";  ls -l /dev/ser* 2>&1
echo "### ls /proc/boot";    ls /proc/boot 2>&1
echo "### df -h";            df -h 2>&1
echo "### mount";            mount 2>&1
echo "### /data";            ls -ld /data /data/IRQ-Fence 2>&1
echo "### tools";            for t in ham hamctrl slay pidin shm_open use qcc gcc make sloginfo; do printf '%s: ' "$t"; command -v "$t" 2>&1 || echo "-"; done
echo "### use devc-serpl011"; use devc-serpl011 2>&1 | head -40
echo "### sloginfo (tail)";  sloginfo 2>&1 | tail -40
echo "### pidin syspage=hwinfo (interrupt/serial entries)"; pidin syspage=hwinfo 2>&1 | head -80
echo "### pidin syspage=intrinfo"; pidin syspage=intrinfo 2>&1 | head -60
echo "### end"
