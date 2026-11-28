# SHOOT06 R7-C04-B1 — controlled RAW session stop

Classification: **HARDWARE CHECKPOINT** for the original experimental C04-B1 build on Canon EOS 5D Mark IV firmware 1.3.3, in **RAW+L**. This branch records the checkpoint pending source integration. It does not claim that a fork build was tested on camera or that Post Deflicker is a usable menu feature.

## Provenance and dependency

- Fork: `corebees/magiclantern_simplified`, branch `5d4/shoot06-post-deflicker`, created from `5d4/rawphoto-xmp-queue` HEAD `29ec35b116d2be9000e1d65d569def67c5872635`. That parent stages the guarded RAWPHOTO01 R33 diagnostic block and R34's exact source delta as a research patch. The SHOOT06 C03-B1 composition and C04-B1 source are **not yet in this branch**.
- Experimental baseline: C03-B1 snapshot at `/home/corebee/5D4.133-WORKING/SHOOT06-POST-DEFLICKER/artifacts/SHOOT06-R7-C03-B1-LOGGER-INDEPENDENT-20261128-140819-6/source/`. Candidate: C04-B1 snapshot at `.../artifacts/SHOOT06-R7-C04-B1-CONTROLLED-STOP-20261128-161956-63136/source/`. The candidate log shows only `src/debug.c` in the C03→C04 patch, with a STOPPING state, 250 ms copy wait, 20 s writer drain wait, blocked rearm on timeout, and unchanged shutdown handler. The exact [C03→C04 patch](patches/shoot06-r7-c03-b1-to-c04-b1.patch) has been recovered from the C04 build log and verified against its workcard SHA-256 `0b983ef6eb8624599039e8f1cdba0801d3e1d9d55414afae4d60d4882d1f5499`. The baseline and candidate source snapshots remain in the owner's VM and are not accessible in this repository session.
- The VM source reported Git HEAD `77bfce0ff4b08b93e0ae6719a883f14ad2ab8a33` with many modified files. HEAD alone is not the source identity. The exact C03 and C04 `debug.c`, hashes, patch and dependency comparison must be reviewed before staging source. Do not copy the full experimental tree.

## Build and camera evidence for the original snapshot

C04-B1 isolated build: `BUILD_RC=0`; `autoexec.bin` 293728 bytes, SHA-256 `e6b3ace1472a074f08694ae0e291a5b0ee56a76d9b8b6fd7f2a0d76035830658`; symbol file SHA-256 `524be496318bb64f32f354ebc9e636a9d9b823b0343541ec09a16623bbc25c72`; ZIP SHA-256 `42f638782f0c7a601bb6f7cf3cdf88501a29b5a60d57f1ad7f8eb72aa3daa94a`. Build manifest SHA-256 `58f579533d6fe05ae736cc25beb40b4bbcada8c728bd2192116841b7a23150d6`.

- H1C collected 10 CR2, 10 JPEG companions and 10 diagnostic XMP in RAW+L on unchanged C04-B1. The first differential reported `NOT_PASSED` despite Bayer, XMP, raw identity and lifecycle subchecks passing. H1C-R1 reran the frozen comparator from its original tools directory with its decoder dependency available, against the preserved capture. It reported `COMPARATOR_RC=0`, `RAW_PLUS_L_DIFFERENTIAL=PASS`, 10/10 frame PASS, cadence, backlog and controlled export gates PASS. This was a comparator environment correction, not a rebuild or a second capture.
- H2A owner report and read-only card audit cover normal startup, cancellation before and after capture, an unarmed capture, rearm and Canon log export. Its lifecycle gates passed. The owner reported no freeze or Err70, unchanged RTC and normal shutdown within one power session.
- H2B owner report and read-only card audit cover automatic timeout after about 60 seconds, a subsequent capture, rearm and export, preserved timeout record and session isolation. Its timeout gates passed. The owner again reported no freeze or Err70, unchanged RTC and normal shutdown.

Evidence is kept in the persistent workcard `/home/corebee/5D4.133-WORKING/SHOOT06-POST-DEFLICKER/`, with duplicate text logs under `logs/` and `/tmp/` verified by the workcard runs. Key log names:

- `SHOOT06-R7-C04-B1-CONTROLLED-STOP-20261128-161956-63136.txt`
- `SHOOT06-R7-C04-H1C-RAW-L-DIFFERENTIAL-20261128-174125-63136.txt`
- `SHOOT06-R7-C04-H1C-R1-COMPARATOR-RESUME-20261128-175228-63136.txt`
- `SHOOT06-R7-C04-H2A-R1-LIFECYCLE-VALIDATION-20261128-175934-63136.txt`
- `SHOOT06-R7-C04-H2B-R1-TIMEOUT-VALIDATION-20261128-180926-63136.txt`

The H2B manifest SHA-256 is `91fef38f6db900f71d1597135e01c12cd1f38f269dfc71dc08a641bee9830ac3`. The H2B handoff files were reported identical at SHA-256 `786320518ba9c8da55ee09c516e6e3a71b78bb38bf66798941d58c9d91c60d34`. A later D1-R1 diagnostic snapshot preserves C04 and adds RAW-only telemetry; it is a separate, untested `RESEARCH UPDATE` and is not part of this hardware checkpoint.

## Limits and next integration step

RAW-only remains unresolved; real native FIO overlap was not demonstrated by the earlier R34 synthetic hold. The existing C04 shutdown handler was unchanged, so shutdown integration beyond the observed normal power-off has not been claimed. The original hardware result does not validate any adapted fork binary. Import and review the exact C03→C04 source with its preceding dependencies, compile the isolated fork composition, then test that exact new binary on 5D IV 1.3.3 before upgrading its status. No promotion to `main`, tag or release.
