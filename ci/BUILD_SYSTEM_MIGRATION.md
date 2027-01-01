# FastLED Python Build System (historical)

This document used to describe a standalone Python example build system
(`ci/build_system/`, the `ci/fastled_build` CLI and the
`test_example_compilation*.py` scripts). That code has been removed, and none of
its commands work any more.

Use the current entry points instead:

- `bash test --examples <Example>`: build and run examples on the host through
  Meson (see `ci/meson/README.md`).
- `bash compile <board> --examples <Example>`: build examples for a board
  (see `ci/README.md`).

The original text is in git history.
