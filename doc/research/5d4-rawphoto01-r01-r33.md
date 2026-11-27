# RAWPHOTO01 R01–R33 — RAW buffer to queued XMP research

Status: **RESEARCH UPDATE on the fork**. The original experimental work includes several hardware checkpoints on a Canon EOS 5D Mark IV with firmware 1.3.3. This branch stages the cumulative R33 diagnostic source behind an opt-in gate. No build or hardware run of the fork composition is claimed here.

## Evidence boundary

The source of this timeline is `/home/corebee/5D4.133-WORKING/RAWPHOTO01-BUFFER-RESEARCH/HANDOFF.md`, SHA-256 `745f032370eeecc19584240b9e2d4deac6c402e0ba20a5bb5edd6655d9cb1b3a` in the repository input archive (archive SHA-256 `81b87fde41b31cbdd62421e90bb66f668fa5e47bdcba64ad506f971d3d23617b`). The archive contains R33 and R34 source snapshots, but not the original CR2/XMP files or the full sequence of R01–R32 snapshots and logs. Results before R34 below are summarized from that workcard; they were not independently rerun during fork integration.

| Stage | Workcard finding | Boundary |
| --- | --- | --- |
| R01–R07 | Static ROM and QEMU work located the lossless descriptor and candidate MEM1 `RdBayAddress` path; Canon log export, SHTSS threshold management and event correlation evolved through diagnostic builds. | Static and QEMU findings remain separate from later hardware observations. |
| R08 | **NO-GO** for proving the actual writer-22 MMIO write, positive row-check branch, allocation identity and drained bus writes on the camera with the available observer. | A register value or terminal pointer alone is insufficient to prove end-to-end DMA completion. |
| R09–R13 | Static mapping of the capture-core TCM image resolved the writer-22 register candidate to `0xD0058008`; host preflight and boot checks prepared a passive camera probe. | Physical bus visibility and drain were still unproved. |
| R14–R25 | Successive camera probes observed writer-22 progression, MPU state, MOCom acknowledgement, CAPC metadata, lossless completion and the live descriptor under guarded conditions. | These are checkpoints for the particular still-RAW path, not general buffer ownership guarantees. |
| R26 | One full still RAW: 84 packed Bayer bytes, 48 control pixels across three regions, matched the corresponding CR2 with a unique (0,0) translation and coherent CFA. | One frame and selected regions; no universal lifetime or cache-coherency proof. |
| R27 | Control pixels matched, but the 32×24 photometry grid stopped at 19/24 rows in the 3 ms budget; no P50 result. | An incomplete benchmark, not a photometry PASS. |
| R28–R29 | Halfword loads completed the grid: R28 reported 24/24 rows in 2.012 ms and exact P50; R29 matched five consecutive CR2/P50 records. | These did not yet measure XMP I/O or sustained minimum interval. |
| R30–R30B | First XMP attempt failed at file creation with a long diagnostic name. An 8.3 name and preflight in R30B yielded five matching CR2/P50 and physical diagnostic XMP files. | R30 failure cause was a hypothesis; R30B used neutral XMP exposure. |
| R31–R32 | Diagnostic XMP included estimated black level and an EV correction. R31 matched five frames at roughly 2 s; R32 used a stratified grid and matched five more frames, but one XMP I/O took 2.275 s on the final frame. | Sparse P50/black sampling is not proven equivalent to upstream Post Deflicker across scenes; the I/O stall cause was not established. |
| R33 | A separate task wrote ten diagnostic XMP files from a bounded FIFO of ten per-session records while capture and photometry continued. Ten CR2, Bayer controls, P50, black level, EV and XMP contents passed the workcard comparison. | Queue peak was one; real FIO reached 2.287 s on the final record, so no next enqueue occurred during that stall. |

## R33 source staged in this fork

The exact experimental R33 `src/debug.c` snapshot has SHA-256 `5c81a186abc9be4db3fc0ce7f6518fb58f7e902d39c00dce2888d75571e23708`. Commit `5db71efa0852aa36a2bc4412e0efdde4e690baf5` takes only its RAWPHOTO diagnostic block, plus the required includes, three Debug controls and semaphore initialization, into the fork's `src/debug.c`. The block is byte-identical except for the outer feature gate `CONFIG_5D4_133 && CONFIG_RAWPHOTO01_RESEARCH`. The opt-in macro is undefined by default. No experimental `zebra.c`, GUI, compositor or generated binary was copied into the fork. The source in this branch is an adaptation and has **not** inherited the original hardware validation.

The attempted fork `build/debug.o` compilation never reached a compiler: `/usr/bin/arm-none-eabi-gcc` is absent in the review environment. Build and review in an isolated WSL fork checkout with the gate off and then enabled; record the exact source diff, command, object and binary hashes, and any errors. Do not flash an unverified fork image. The R34 pause, source delta and its separate hardware evidence are documented in [R34](5d4-rawphoto01-r34-xmp-queue.md). Neither checkpoint makes the `Post Deflicker` menu placeholder usable yet.
