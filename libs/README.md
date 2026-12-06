# Third-party code

Only these two code dependencies are allowed (see program/docs/DESIGN.md). Both are git submodules, added by `program/scripts/bootstrap.*`. The fonts and the button pictures are assets, kept here because they're external.

| Path            | Project       | Licence  | Used for                                                                 |
|-----------------|---------------|----------|--------------------------------------------------------------------------|
| `SDL/`          | SDL3          | zlib     | window, input, gamepads, audio, file dialogs                             |
| `tinycc/`       | TinyCC        | LGPL     | compiling generated code on the user's PC (built as `sbpc-tcc`)          |
| `fonts/`        | Inter Tight, Space Grotesk, JetBrains Mono | OFL 1.1 | the launcher's and the in-game overlay's text, baked into `ui_fonts.h` |
| `kenney/`       | Kenney Input Prompts | CC0 | the button pictures (`prompts.h`)                                      |

TinyCC comes from the GitHub mirror `github.com/TinyCC/tinycc`, because its main host (repo.or.cz) returns HTTP 451 to UK connections.

TinyCC is built as a separate program, `sbpc-tcc`, that the launcher runs; it is never linked into SBPC, so the LGPL stays separate from SBPC's MIT code.

Until 0.4 the launcher drew the Half Eighties pixel font (`half-eighties/`); since the PCUP Launcher (2026-12-06) it uses the overlay's fonts, and Half Eighties is no longer included.
