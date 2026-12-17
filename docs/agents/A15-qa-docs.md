# A15 - qa-docs

**Mission:** make the cross-platform release verifiable: consolidated test matrix, manual QA scripts, docs, and the integration checks that only make sense once everything has merged.

**Owns:** `docs/QA.md`, `docs/PORTING.md` (rewrite to "status", not "plan"), `README.md`, `docs/PLUGIN_TOOLS.md` (OS notes), `tests/unix/*` glue + `cmake/modules/tests_unix.cmake`, `.github/workflows/portable.yml` (extend jobs), `IMPL.MD` (final sections).
**Depends on:** all other agents (runs last).

## Deliverables
1. `docs/QA.md`: a matrix (rows = features from `IMPL.MD` + this project's scope, columns = Windows / macOS arm64 / macOS x86_64 / Linux X11 / Linux Wayland) with status `verified-by-test`, `verified-by-human`, `builds-only`, `n/a`. Plus a step-by-step **manual QA script** per OS (install, permissions, first-run setup, rebinding, a voice command, multi-conversation reply/dismiss, settings pages, update). Each agent's PR notes feed this table.
2. CI: `tests_unix.cmake` builds `tests/unix/*.cpp` into `vc_unix_tests`; extend `portable.yml` to run them on ubuntu/macos, run the offscreen Qt tests (`QT_QPA_PLATFORM=offscreen`), and the CLI speech self-test with cached models. Keep total CI time reasonable (cache sherpa packs/models/Qt).
3. Integration checks after the merges: `voicecontroller_cli --tool list` equality across OSes (diff against Windows modulo documented exceptions), config migration (old `ptt_button`) on all OSes, a scripted end-to-end run with a fake provider on Linux CI (`--ask` through the Assistant), packaged artifact smoke tests.
4. Docs: README (install per OS, permissions, rebinding, troubleshooting: Wayland, macOS permissions, missing helper binaries), `PORTING.md` -> "Platform status" with honest gaps, `PLUGIN_TOOLS.md` OS caveats, `IMPL.MD` final section.
5. A **release readiness report** (<= 1 page): what is verified, what needs human testing on real hardware, known gaps.

## Acceptance
* No claim of "works" without a table entry. Every `builds-only` cell has a manual QA step listed.
