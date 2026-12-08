# Fujifilm Film Simulations & FilmPost (Flagship)

| | |
| :--- | :--- |
| **Status** | **Verified on camera (device tested, Flagship):** `ILCE-6400` 2.00 (`8.2.5.7`, Mod Loader v2 — `FilmSimulations.mod` 13 looks + `KEY_POWER_OFF` H01 auto-restore + `FilmPost.mod` Follow-mode single-shot / RAW+JPEG burst / detach in [E0822](../../docs/evidence/0822-a6400-8257-physical-hardware-filmsims-and-mlv2-post-menu-fix.md), Movie `PP8` 13 looks in [E0823](../../docs/evidence/0823-a6400-8257-physical-hardware-movie-film-sims.md)). **Emulator only:** `ILCE-6400` 2.00 (`8.2.6.0`, Unicorn + packaged QEMU Follow-mode IPC [E9316](../../docs/evidence/9316-m4-filmsims-round4-hardening-and-qemu-follow-ipc.md)), `ILCE-6400A` 1.01 (`FilmPost_ilce6400a.mod`), `ILCE-7C` 2.03 (`mods/ilce_7c_203/FilmSimulations.mod`, Unicorn [E0833](../../docs/evidence/0833-a7c-203-and-a7m3-404-filmsim-filmpost-and-video-mod-ports.md), [E0840](../../docs/evidence/0840-a7c-203-a7m3-404-lvm2-filmsim-and-movienr-packages.md)), `ILCE-7M3` 4.04 (`mods/ilce_7m3/FilmSimulations.mod`, Unicorn [E0833](../../docs/evidence/0833-a7c-203-and-a7m3-404-filmsim-filmpost-and-video-mod-ports.md), [E0840](../../docs/evidence/0840-a7c-203-a7m3-404-lvm2-filmsim-and-movienr-packages.md)) |
| **Tested on** | `ILCE-6400` 2.00 (`8.2.5.7`, `oril_id 644d3380`), 2026-12-02 ([E0822](../../docs/evidence/0822-a6400-8257-physical-hardware-filmsims-and-mlv2-post-menu-fix.md), [E0823](../../docs/evidence/0823-a6400-8257-physical-hardware-movie-film-sims.md)) |
| **Author** | [taylptrsn](https://github.com/taylptrsn) |
| **Known issues** | `FilmSimulations.mod` hooks `EventManager::push` so it cannot be ON alongside another `EventManager::push` mod (`tgl_err 2`); Movie `PP8` recorded MP4 color parity and Movie `PP Off` hardware verification remain open ([E0823](../../docs/evidence/0823-a6400-8257-physical-hardware-movie-film-sims.md)) |
| **Not tested yet** | Physical camera runs on `ILCE-6400` `8.2.6.0`, `ILCE-6400A` 1.01, `ILCE-6100` 1.00, `ILCE-7C` 2.03, and `ILCE-7M3` 4.04; recorded MP4 parity in Movie `PP8` on `ILCE-6400` `8.2.5.7` |
| **How to revert** | Toggle OFF in `MENU → Mods`, or power off (RAM-only; automatically restores stock Photo `COLOR_A0_PA` and Movie tables on `OFF` and `KEY_POWER_OFF`, hazard H01) |
| **What to send back** | Camera model/firmware, `/tmp_bt/mods/film_sims.log` (and `film_post.log`), and paired Stock vs Look `.ARW`/`.JPG` captures via a [physical test report](../../.github/ISSUE_TEMPLATE/physical-test-report.yml) |

---

## Overview

**Fujifilm Film Simulations** (`FilmSimulations.mod`) and its companion **FilmPost** (`FilmPost.mod`) bring calibrated, reversible in-camera film looks, grain, halation, Color Chrome, and clarity to Sony BIONZ X cameras through Mod Loader v2.

- **13 built-in film looks:** `Acros`, `Astia`, `Classic Chrome`, `Classic Neg`, `Eterna Bleach Bypass`, `ETERNA`, `Gold 200`, `Nostalgic Neg`, `Portra 400`, `Pro Negative`, `Reala Ace`, `Velvia`, and `Vision3 800T` (plus `Stock`).
- **Unified Photo & Movie Live View ribbon (`FilmSimulations.mod`):**
  - Starts collapsed as a HUD-safe simulation badge (`FS` / `P8`) when toggled ON in `MENU → Mods`, with zero ISP writes until a look is picked.
  - Automatically detects `PP Off` (Stills & Movie Standard), `PP8` (Movie S-Log3 / S-Gamut3.Cine with live `COLOR_B8` + `cc_out` double-buffer updates), or other Picture Profiles (`PP BYPASS`).
  - Keeps independent Stills vs `PP8` look memory, gates Still-only `[Grain]` / `[Hal]` chips in `PP8`, and restores both pipelines on `OFF` or `KEY_POWER_OFF` (H01).
  - Publishes `/tmp_bt/mods/fuji_recipe_state.bin` so `FilmPost.mod` follows the active look automatically.
- **In-camera JPEG post-processing (`FilmPost.mod`):**
  - Hooks JPEG encode to apply configurable film grain, halation, Color Chrome, clarity, and toning.
  - Defaults to **Follow FilmSim** mode with zero-cost bypass whenever `FilmSimulations.mod` is on `Stock` or OFF, and supports `Follow FilmSim | Manual | Off` via its `MENU → Mods` submenu.
- **Customizable offline:** Build, inspect, and export custom `.bzlook` presets and `.mod` packages in [BIONZ Look Lab](../../docs/BIONZ_LOOK_LAB.md).

## Supported Targets

| Target | Build | Status |
| :--- | :--- | :--- |
| `ILCE-6400` 2.00 (`8.2.5.7`) | `mods/film_sims/FilmSimulations.mod` · `mods/film_sims/film_post_mod/FilmPost.mod` | **Verified on camera (device tested)** ([E0822](../../docs/evidence/0822-a6400-8257-physical-hardware-filmsims-and-mlv2-post-menu-fix.md), [E0823](../../docs/evidence/0823-a6400-8257-physical-hardware-movie-film-sims.md)) |
| `ILCE-6400` 2.00 (`8.2.6.0`) | `mods/film_sims/FilmSimulations.mod` · `mods/film_sims/film_post_mod/FilmPost.mod` | **Emulator only** (Unicorn + QEMU Follow-mode IPC, [E9316](../../docs/evidence/9316-m4-filmsims-round4-hardening-and-qemu-follow-ipc.md)) |
| `ILCE-6400A` 1.01 | `mods/film_sims/film_post_mod/FilmPost_ilce6400a.mod` | **Emulator only** |
| `ILCE-7C` 2.03 | `mods/ilce_7c_203/FilmSimulations.mod` · `mods/film_sims/film_post_mod/FilmPost.mod` | **Emulator only** (Unicorn, [E0833](../../docs/evidence/0833-a7c-203-and-a7m3-404-filmsim-filmpost-and-video-mod-ports.md), [E0840](../../docs/evidence/0840-a7c-203-a7m3-404-lvm2-filmsim-and-movienr-packages.md)) |
| `ILCE-7M3` 4.04 | `mods/ilce_7m3/FilmSimulations.mod` · `mods/film_sims/film_post_mod/FilmPost.mod` | **Emulator only** (Unicorn, [E0833](../../docs/evidence/0833-a7c-203-and-a7m3-404-filmsim-filmpost-and-video-mod-ports.md), [E0840](../../docs/evidence/0840-a7c-203-a7m3-404-lvm2-filmsim-and-movienr-packages.md)) |

## Install & Usage

1. Use the [Mod Manager](../../docs/MOD_MANAGER_GUI.md) (`scripts/launch_mod_manager.bat` / `scripts/launch_mod_manager.sh`) or stage `FilmSimulations.mod` and `FilmPost.mod` via Mod Loader v2 (`E:\mods\` or `/tmp_bt/mods/`).
2. In `MENU → Mods`, toggle **Fujifilm Film Simulations (Photo & Movie)** **ON** (and optionally **Film Post (Grain, Chrome & Clarity)** **ON**).
3. In Live View, open the collapsed badge (`FS` / `P8`) to cycle looks with the D-pad or touch ribbon; press `ENTER` to lock or `MENU` to disarm.
4. Toggle **OFF** in `MENU → Mods` or power off normally (`KEY_POWER_OFF`) to restore all stock ISP tables cleanly.

## Attribution

- Created and calibrated by **[taylptrsn](https://github.com/taylptrsn)**.
