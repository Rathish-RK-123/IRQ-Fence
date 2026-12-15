# Security and privacy audit (hardening pass, 2026-12-15)

**Scope**
- Every file tracked on `feature/qnx-native-independent`: 357 files at `661013b`, plus the files added by this pass.
- The full history of every published commit (3 commits).
- The commit metadata: author and committer.

**Method**
The scan is `tools/security_scan.sh` (POSIX sh + grep -E; `--history` also scans every line ever added in git history). It looks for the following, with no secret value ever printed.

HIGH classes:
- private keys;
- GitHub tokens;
- AWS keys;
- Slack and bearer tokens;
- password assignments;
- e-mail addresses other than GitHub noreply addresses;
- private IPv4 addresses;
- Windows user-profile paths;
- SSH key fingerprints;
- tracked binaries.

INFO classes:
- key file names;
- the default QNX user name;
- the target host name.

Each finding prints the class, file and line, with the matched text masked. The tracked PDF was checked separately: its metadata names no author, and its creator is a document tool.

## Findings by severity

| Severity | Finding | Where | Action |
|---|---|---|---|
| Medium | Private addresses of the development hotspot network: the target's address (two leases over time), the host's address and the broadcast address | 4 evidence files: `evidence/env/pi_tcp22.txt`, `evidence/env/pi_ssh_batchmode_probe.txt`, `evidence/recovery2/R2_readonly_inspection_ip82.txt`, `evidence/TARGET_ADDRESS_NOTE.md` | **Redacted in the tree.** Byte-exact substitution with `<PI_ADDRESS_A>`, `<PI_ADDRESS_B>`, `<HOST_ADDRESS>`, `<SUBNET_BROADCAST>`, so the technical content (ports, timings, outputs) is unchanged. The unredacted originals are kept **locally, outside the repository**, with their hashes. Original hashes are not published: with one varying byte they would reveal the address |
| Low | The same addresses in git history (8 added lines) | commits up to `661013b` | Not rewritten: removing them needs a history rewrite and a force-push, which is forbidden. Exposure: addresses of a private, temporary network; not reachable from the Internet. **No rotation is needed**: no credential, key or token was ever committed |
| Info | Name of the SSH key *file* used for the target (not the key) | 15 lines in docs and scripts | Kept: a file name is not a secret, and the scripts need it |
| Info | `qnxuser` (default QNX image user), `qnxpi` (target host name in `uname` output) | evidence, docs | Kept: these are image defaults, not personal data, and they are part of the recorded evidence |
| None | Private keys, tokens, passwords, AWS keys, personal e-mail addresses, Windows user paths, SSH fingerprints, tracked binaries | — | None found, in the tree or in the history |
| None | Commit identity | all commits | Only the GitHub noreply identity is used |

## Residual risks

- **History.** It contains the private hotspot addresses above (L-72). They are low risk and cannot be removed without a forbidden force-push.
- **Scan coverage.** The scan is pattern-based. It finds the listed classes, not every possible secret: a password in free prose, for example, would be missed. Every file added in this pass was also reviewed by hand in the full diff.
- **Operator identity.** `irqf-svcd` trusts the effective uid. Any root process is an operator, and there is no `secpol` policy (L-62).
- **State directory.** It is `0700 root`. Records carry a CRC-16 against corruption, which is not authentication (L-27).
- **Fault-injection commands.** The sample driver's resource manager accepts commands such as `storm` and `crash-in-service` from root. A production driver must not ship them.

## Final scan

`sh tools/security_scan.sh` was run on the final tree before the push: the HIGH count was 0. `sh tools/security_scan.sh --history` reported the private-IPv4 class only, and it lies in history alone (L-72). The output is in `evidence/hardening/security_scan_tree.txt` and `security_scan_history.txt`.
