# SHOOT06-RC1: Classic and Adaptive Post Deflicker

Fork classification: MAIN MILESTONE (SHOOT06-RC1), Canon EOS 5D Mark IV FW 1.3.3.
The earlier experimental CLEAN01 candidate was a HARDWARE CHECKPOINT.

The tested experimental candidate is CLEAN01-A01 in
`/home/corebee/5D4.133-WORKING/SHOOT06-POST-DEFLICKER/artifacts/SHOOT06-CLEAN01-A01-20261210-230505/source`.
Its `autoexec.bin` SHA-256 is
`57cf39e21e2789c6fa57dd67ba4cceadbd0d560b79bdc9d1c387a17c35ad1046`.
The CLEAN01-H01 hardware run was reported 10/10 PASS; the final card audit
found 21 XMP files for 22 CR2 files, with one intentionally excluded dark
frame and zero new Canon logs. Adaptive endurance reached 520 frames.
No freeze, Err70 or RTC anomaly was observed in that run.

Fork integration starts at `b00950f176ece15c772d3da53421ea8c41f27afb`.
It also carries the existing Advanced Bracketing and Intervalometer branch
changes. The Post Deflicker backend block in `src/debug.c` and the eight
`src/rawphoto_*.h` files were transferred byte-for-byte from CLEAN01-A01.
`src/shoot.c`, `src/menu.c`, `src/menu.h`, `src/mem.c` and `src/mem.h` carry
only the required menu and allocator dependencies. The unrelated experimental
GUI/LiveView changes were not copied. The resulting fork tree has a different
hash and binary from the tested experimental candidate; its hardware status
must be established separately.

Original source SHA-256 (selected):

| File | SHA-256 |
| --- | --- |
| `src/debug.c` | `9bf445fe782af7870e79d6d0d287b6de17ed87eeeb0aafd5ab36db47314c1415` |
| `src/shoot.c` | `fb400fd5a283fab5eac8fbcc36d83f058c6fe6fddedff5b1e31fa50e270d3999` |
| `src/menu.c` | `09653e26d423432be068650cbbab06108f4db4128d2bfacb2da8b64e6d9e97f1` |
| `src/mem.c` | `93c3f161f87ffc5a8243d05f0ff50c5a6c29a9e66887284ee77e5d1405632819` |

The transferred source manifest is in `SHOOT06-RC1-SOURCE.zip`, with SHA-256
`985e61ef0727cf3236f41de963998fedef4772fec25a8ecad146f5a9d20d1841`.
The handoff SHA-256 is
`61985e97db9f1df1669389c6e003324c3fb4cb94083ae75a1f940d218825ef81`.

Known limits: fast consecutive-shot abort remains under investigation;
the Low Signal threshold is provisional; real lamp flicker and low-light
validation are pending; no claim of unlimited memory capacity. Global
NotifyBox and half-shutter GUI behavior are separate work.

Fork build and hardware result, 2026-12-11:

- Built source commit in the isolated WSL clone:
  `0b12ed50a2d7ef9d24db80c234c8aa04393425b0`;
  tree: `5e274c467a496607cb7c7663385d2a8935240446`.
- WSL build PASS; `autoexec.bin` 266400 bytes, SHA-256
  `aaf7023d45516fbf399ac0af6a922758b1569248c2fc923bab9712ea8269f5bf`.
- The user installed this binary on the 5D IV and reported three shots
  across Classic and Adaptive plus regression checks, with no freeze,
  Err70 or other observed bug at the time. Per-mode shot counts and XMP
  counts were not recorded. A subsequent GUI regression was reported:
  Canon GUI flash on ML entry and unwanted Quick Review on exit. The
  separately built and hardware-tested GUI restoration is documented in
  `5d4-shoot06-rc1-gui-restored.md`.
- RTC, shutdown behavior and new Canon LOG counts have no explicit audit
  for this fork binary. The original CLEAN01 10/10 run and 520-frame
  endurance result must not be attributed to the fork build.

SHOOT06-RC1 is the feature release candidate, classified MAIN MILESTONE
for this fork branch. The CLEAN01 10/10 and 520-frame tests already
establish the original implementation's endurance; the fork smoke test
establishes that the integrated build runs on the camera. The two binary
provenances remain distinct. No `main` promotion, GitHub tag or release
is proposed.
