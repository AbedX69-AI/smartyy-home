# 6. clang-format on changed files only

**Status:** Accepted
**Date:** 2026-07-29

## Context

Adding `.clang-format` raised the question of whether to apply it. Running it
across the existing 120 firmware files rewrites roughly 15,000 lines.

Two things make that different from the equivalent Python and JavaScript
reformat, which were applied in full:

1. **It cannot be verified here.** There is no ESP-IDF toolchain in the
   development environment. The host test suite covers a subset of sources;
   the rest would be reformatted and unverified until someone flashed hardware.
2. **It would bury everything else.** A 15k-line mechanical diff sitting on top
   of a protocol rewrite makes both unreviewable.

## Decision

`.clang-format` is the documented style for firmware, derived from what
`components/` already looks like rather than an off-the-shelf preset — 4-space
indent, 100 columns, aligned trailing comments, `SortIncludes: false` (the
include order is meaningful and not what clang-format would infer).

CI checks formatting on **changed files only**, diffing against the base
commit. New and edited code converges on the style without a big-bang rewrite.

## Consequences

- The firmware tree is not uniformly formatted today, and will not be for a
  while. That is an accepted, visible cost.
- Anyone touching a file should run `clang-format -i` on it.
- Python (`ruff format`) and JavaScript (`prettier`) _are_ enforced repo-wide,
  because both are covered by tests that verify the reformat did not break
  anything.
- If the firmware ever gets full CI compile coverage across all sources, this
  decision is worth revisiting.
