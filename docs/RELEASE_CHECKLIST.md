# Release checklist (framework, API 2)

A release candidate of the generic framework may be tagged only when every **required** line is checked, with evidence. RC1 (build 25) and RC2 (build 29) are historical and are never rebuilt or overwritten. The next release uses new paths (RC3).

## Required: gates for a release candidate

| # | Gate | How | State on `feature/qnx-native-independent` (2026-12-15) |
|---|---|---|---|
| 1 | Clean tree, on the release branch, commit recorded | `git status`, `git rev-parse HEAD` | done at the push of this pass |
| 2 | Master validation passes on the reference target | `sh tests/run_all_validation.sh` → `RESULT: all required items passed` | **passed** (`evidence/hardening/validation/`) |
| 3 | No HIGH finding in the secret/privacy scan of the tree | `sh tools/security_scan.sh` (host) | **passed** |
| 4 | History scan reviewed | `sh tools/security_scan.sh --history` | reviewed; L-72 accepted (private hotspot addresses) |
| 5 | MANIFEST.sha256 regenerated and verified in a fresh clone | — | done at the push |
| 6 | Docs updated: README, KNOWN_LIMITATIONS, VALIDATION_MATRIX, PRODUCTION_READINESS, SUPPORTED_QNX_VERSIONS and the integration/API docs | review | done |
| 7 | Package built with checksums; install, upgrade and rollback tested | `test_lifecycle.sh`, `package_install_test.sh` | **passed** |
| 8 | Build-29 binaries and RC1/RC2 packages untouched | compare against `docs/BINARY_HASHES.md` | untouched (not rebuilt, not redeployed) |

## Required before calling it **production** (not met)

| # | Gate | State |
|---|---|---|
| P1 | A real (third-party or product) driver integrated and fault-injected on its hardware | **PENDING**: no driver available |
| P2 | `run_all_validation.sh` passes on the product's QNX release and architecture | **BLOCKED**: only QNX 8.0.0 / AArch64 available |
| P3 | Boot start tested in the real boot sequence (controlled reboot) | **BLOCKED**: needs owner approval |
| P4 | Power-loss test of the state directory on the product's storage | **BLOCKED**: no rig |
| P5 | Hours-long soak with real traffic | not done (30-minute synthetic soak only) |
| P6 | Service supervised (HAM or equivalent) and privileges restricted | not done (no HAM on the image) |
| P7 | Policy tuned per device from measured legitimate peak traffic | per product |

## Never

- Force-push, or rewrite published history.
- Merge into `main` or create a GitHub release without the owner's approval.
- Overwrite a release directory, the deployed build-29 binaries, or historical evidence.
- Claim a platform, a driver or a measurement that the evidence does not show.
