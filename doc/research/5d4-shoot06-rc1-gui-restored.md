# SHOOT06-RC1 — restore 5D4 GUI lifecycle

Classification: HARDWARE CHECKPOINT. Target: Canon EOS 5D Mark IV FW 1.3.3.

Repository: `corebees/magiclantern_simplified`; integration branch:
`5d4/shoot06-post-deflicker`. Baseline branch tree:
`edafe4fa8fedeaebad04ec7e9091f8f1fba63ef1`.

The original RC1 fork binary (SHA-256
`aaf7023d45516fbf399ac0af6a922758b1569248c2fc923bab9712ea8269f5bf`)
showed a Canon GUI flash after ERASE entered ML and unwanted Quick Review
on leaving ML. The scoped Post Deflicker integration had not brought over
the experimental 5D4 GUI lifecycle dependencies.

The follow-up candidate `SHOOT06-RC1-GUI-R02-R1-20261211-180633` restores
the twelve source/configuration files listed below from the hardware-tested
source. The replayed patch is byte-identical to `GUI-R02-R1.patch` (SHA-256
`44d10690b4429870ab3259c9ac425c5db9ea4cd104a2b0254929396068b3d88b`):

- `platform/5D4.133/consts.h`, `platform/5D4.133/features.h`;
- `src/bmp.c`, `src/compositor.c`, `src/gui-common.c`, `src/gui.c`,
  `src/menu.c`, `src/propvalues.c`, `src/propvalues.h`, `src/shoot.c`,
  `src/vram.c`, `src/zebra.c`.

The Post Deflicker RAWPHOTO/Adaptive backend was not changed. The exact
tested files retain the already-integrated Intervalometer and EXPO gates.
The remaining experimental differences in `src/console.c` (diagnostic font)
and `platform/5D4.133/property_whitelist.h` (reordered entries/comments)
were excluded.

WSL build PASS. Candidate `autoexec.bin`: 306688 bytes, SHA-256
`a4456f235ace34a087a702b87f31235884ea4a74a9de202dc8a66853969beb42`.
Its `ML/modules/5D4_133.sym` has SHA-256
`9d1e277e2b6f26ab2ca54d1f3ebed684068bf8665027c163074ac27cfbf0415e`.
Both are build evidence and are excluded from Git.

Hardware test `SHOOT06-RC1-GUI-R02-R1-H03-20261211-182205`:

- GUI entry and exit PASS: entry flash and unwanted Quick Review resolved.
- Classic: 5 CR2 and 5 XMP, session `00004fec`.
- Adaptive: 12 CR2 and 12 XMP, session `000138bb`, smoothing 7,
  Scene Guard 0.6 EV; numeric parity PASS, maximum absolute error
  `0.000010285495 EV`, zero detected scene cuts.
- Advanced Bracketing, Intervalometer and Zebra: user-reported PASS.
- Total 17 CR2 / 17 XMP; zero new diagnostic LOG; final file audit PASS.
- No freeze, Err70 or RTC anomalies reported.

The preliminary H02 inventory was incomplete and is superseded by H03.
The earlier 520-frame endurance was performed on the experimental source;
it was not repeated for this fork candidate. RAW+JPEG is the validated
capture path. RAW-only behavior and real-world artificial-light flicker
evaluation remain separate work.

Persistent evidence in the VM:
`/home/corebee/5D4.133-WORKING/SHOOT06-POST-DEFLICKER/artifacts/SHOOT06-RC1-GUI-R02-R1-20261211-180633/`
and
`/home/corebee/5D4.133-WORKING/SHOOT06-POST-DEFLICKER/artifacts/SHOOT06-RC1-GUI-R02-R1-H03-20261211-182205/`.
The source transfer archive `SHOOT06-RC1-GUI-FINAL-SOURCE.zip` has SHA-256
`5d77d3aa985c62c1c46365a36428f4944a1fb2adbf6fa2f2bc102b75c8b35eea`.

No tag, release or `main` promotion is proposed.
