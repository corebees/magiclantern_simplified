# RAWPHOTO01 R34 — asynchronous XMP queue under an injected backlog

Status: **HARDWARE CHECKPOINT of the original experimental source** on a Canon EOS 5D Mark IV, firmware 1.3.3. This document is a research update on the fork: the R34 code has not been ported or hardware tested from this branch. No release is implied.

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

The baseline for this documentation branch is `5d4/port` at `ec7ee6a8fc5f5eaf4faee05bdf49dad9eb8c6b92`. Relative to that fork baseline, the R34 experimental `debug.c` adds about 1,397 lines and `zebra.c` contains over 10,000 added lines, including other experimental work. Do not replace those whole files or import the entire dirty development tree. Identify and port the minimal R01–R33 dependencies in small source commits before adding the R34 diagnostic delta. Build and test the resulting fork image independently on firmware 1.3.3, then record freeze/Err70, RTC, shutdown, real FIO overlap and relevant regressions. Do not promote this source to `main`, create a tag or publish a release from this checkpoint.
