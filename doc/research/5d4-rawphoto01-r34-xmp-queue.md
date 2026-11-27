# RAWPHOTO01 R34 — asynchronous XMP queue under an injected backlog

Status: **HARDWARE CHECKPOINT of the original experimental source** on a Canon EOS 5D Mark IV, firmware 1.3.3. This branch stages the cumulative R33 diagnostic source behind a research gate that is off by default. R34 code has not been ported into the build, and neither fork composition has been hardware tested. No release is implied.

## Source provenance

The original workcard is `/home/corebee/5D4.133-WORKING/RAWPHOTO01-BUFFER-RESEARCH/HANDOFF.md`, section R34. The experimental checkout manifest reported branch `5d4-133-candidate`, HEAD `77bfce0ff4b08b93e0ae6719a883f14ad2ab8a33`, and an extensively modified working tree. The exact tested candidate is the R34 source snapshot under `artifacts/R34-XMP-BACKLOG/source/` in the separate repository input archive, not that Git HEAD alone. The archive SHA-256 is `81b87fde41b31cbdd62421e90bb66f668fa5e47bdcba64ad506f971d3d23617b`.

R34 is a variant of the R33 experimental snapshot. A comparison of the two source snapshots in that archive found only these changed files among 1,536 selected text files in each tree:

| File | R33 SHA-256 | R34 SHA-256 |
| --- | --- | --- |
| `src/debug.c` | `5c81a186abc9be4db3fc0ce7f6518fb58f7e902d39c00dce2888d75571e23708` | `0c534f8c792d50028c1a5e5422b9014b1df1ab3023e266ae9f1d38f9d8bfb248` |
| `src/zebra.c` | `5099130acd0bd456c32831b6669788200c94a7a6b768659e0b20e6e0d188188` | `2d9588515edd2e244a5be12e3047cc7ffbff572482e4087cd0991e3939ea010b` |

In `debug.c`, the XMP task sleeps once for approximately 2.7 s after taking the first queue record and before any FIO operation. HOLD timestamps and R34 diagnostic markers were added. `zebra.c` stops registering the legacy R24C–R27 Debug probe group and gates two diagnostic FIO dumps. The asynchronous queue, RAW sampling, photometry and XMP writer already existed in R33; the R34 delta cannot be applied alone to this fork.

The exact [R33→R34 source patch](patches/rawphoto01-r33-to-r34.patch) has SHA-256 `c4fdd18e08273aad5677a159182f67de89a15d53a8b1b6e34904e6ea2cc46839`. Applying it to the two archived R33 files reproduced both R34 files byte for byte. It is a provenance artifact that depends on the R33 experimental source, not a standalone patch for this fork.

The R33 ZIP SHA-256 recorded in the workcard is `cd7a9b6c14f359d989cf82c64f6e762dcacd7575aeabd3e36369fab89d2cd319`. The R34 build ZIP SHA-256 recorded in the workcard and export manifest is `6af60ee97e4917a0be8ff1dea7ea5911c0b4a40050d65a664b4347aa87e1a418`. The review archive excludes generated ZIPs and `autoexec.bin`; the fork review did not repeat either build or binary hash verification.

## Hardware result and limits

The R34 Canon log marker is `000066b7`. Ten shots, CFAB0445–CFAB0454, were recorded at roughly 2 s intervals. The log reports `QUEUE peak=2 done=10 cap=10`, with HOLD lasting 2.699135 s. The second record was queued 669.238 ms before HOLD ended; the writer then drained the queue. The comparison JSON reports PASS for ten CR2/XMP pairs, including sampled Bayer pixels, alignment, median green level, black level and EV. The physical CR2 and XMP originals were not included in the repository input archive; this repository review checked the log and recorded comparison output, not a rerun against the originals.

| Evidence in the input archive | SHA-256 |
| --- | --- |
| `HANDOFF.md` | `745f032370eeecc19584240b9e2d4deac6c402e0ba20a5bb5edd6655d9cb1b3a` |
| `logs/RAWPHOTO01-R34-CFAB0445-0454-LOG001.LOG` | `ec6b7cc75d15f79611f0d579da9b440a43ff314a5630b1ca1b937f6ec80fcce4` |
| `logs/RAWPHOTO01-R34-CFAB0445-0454-COMPARISON.json` | `1aee8c16fc55428d64e3aa30d3e6daba402384046a8180b64f09e73d4642b279` |

The queue result tests a **deliberately injected pause before FIO**. Real FIO durations in this run were 10.913–187.416 ms; no following enqueue overlapped the previous record's actual FIO interval (`native_fio_overlap_pairs: []`). Resilience during a real FIO stall longer than the shot interval therefore remains unverified. Freeze, Err70, RTC drift and shutdown behavior were not explicitly documented for this run. The workflow still uses the diagnostic `Arm writer 22` control and log export; the fork's `Post Deflicker` menu entry remains a placeholder.

## Fork integration

The baseline for this branch is `5d4/port` at `ec7ee6a8fc5f5eaf4faee05bdf49dad9eb8c6b92`. Commit `5db71efa0852aa36a2bc4412e0efdde4e690baf5` stages the cumulative R33 RAW capture, photometry and queued XMP diagnostic in `src/debug.c` only (1,277 added lines). The core block matches the archived R33 source byte for byte apart from its outer guard. Includes, Debug menu controls and semaphore initialization are likewise guarded by `CONFIG_5D4_133 && CONFIG_RAWPHOTO01_RESEARCH`. The second macro is deliberately undefined, so the normal fork build cannot activate the experiment. No unrelated Zebra, GUI or overlay source was imported. The archive contains R33 and R34 source snapshots but no complete sequence of intermediate R01–R32 source snapshots; this commit represents their cumulative R33 result, not 33 reconstructed historical commits.

The build attempt for `platform/5D4.133/build/debug.o` stopped before compilation because `/usr/bin/arm-none-eabi-gcc` is unavailable in the review environment (`make` exit 2, compiler Error 127). The duplicated local log has SHA-256 `4f4eb75dd9c0888909dd8fb060b0656505e6aac0d1d2e9182056b71e76cab6e9`; the VM workcard was not mounted here. Build first with the ordinary gate off, then enable the research macro in an isolated fork checkout and build again in WSL. Review the new diff and independently test the resulting fork image on firmware 1.3.3 before using the experiment on the camera. Only after that should the R34 pause be ported as a separate diagnostic commit. Record freeze/Err70, RTC, shutdown, real FIO overlap and relevant regressions. Do not promote this source to `main`, create a tag or publish a release from this checkpoint.
