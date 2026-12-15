# Target addresses in raw evidence

Files captured before 2026-12-15 (for example `env/pi_ssh_batchmode_probe.txt`, `env/pi_tcp22.txt`, and everything under `pi/`, `qnx_build/`, `qnx_test/`, `hw/`, `recovery/` and `rc1/`) were taken with the Pi at **<PI_ADDRESS_A>**; `.42` was an obsolete address that was never reached. From the second power loss onward (`recovery2/`) the Pi is at **<PI_ADDRESS_B>**. It is the same board and the same QNX 8.0.0 image (build string `2026/06/05-16:21:14EDT`; ed25519 host key unchanged, because the key login succeeded without a host-key warning).

## Controlled redaction (2026-12-15, security/privacy audit)

Raw evidence is otherwise never edited. The only change made to it: the private (RFC 1918) addresses of the
Windows mobile-hotspot network were replaced by placeholders in four files. Nothing else in them changed
(byte-exact substitution; line endings and encoding kept).

| Placeholder | Meaning |
|---|---|
| `<PI_ADDRESS_A>` | the Pi's DHCP address before the second power loss |
| `<PI_ADDRESS_B>` | the Pi's DHCP address after the second power loss (a different address in the same /24) |
| `<HOST_ADDRESS>` | the Windows host's address on the hotspot interface |
| `<SUBNET_BROADCAST>` | the broadcast address of that /24 |

Files: `env/pi_tcp22.txt` (2 substitutions), `env/pi_ssh_batchmode_probe.txt` (4), `recovery2/R2_readonly_inspection_ip82.txt` (3), this note (2).
The unredacted originals are kept by the project owner outside the repository. Their hashes are not published:
each file differs from its redacted form only in a one-byte host number, so a published hash would reveal it.
The addresses remain in the history of commits made before this redaction (see `docs/SECURITY_AUDIT.md`).
