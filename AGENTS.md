# prism-mods Agent Instructions

Standards pin: `AlphaPrism-dev/.github/standards v1`

## Purpose
Single repository for all listed AlphaPrism camera mods, manifests, and release index generation.

## Hard Rules
- English-only repository content.
- Source code is required for every listed mod.
- Do not add new compiled `.mod` binaries to Git history; build release assets in CI.
- Never commit Sony firmware bytes or decompiled firmware output.
- Each mod target must reference a verified firmware identity from `AlphaPrism-dev/devices`.
