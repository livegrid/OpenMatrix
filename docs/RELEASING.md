# Releasing LiveGrid / OpenMatrix Firmware

Releases are **fully automated** via [`.github/workflows/release.yml`](../.github/workflows/release.yml) whenever changes land on `main`. **Do not** manually build/upload release binaries or manually push version updates to downstream repos unless troubleshooting CI.

## How to Cut a New Release

1. **Bump the firmware version** in [`include/GeneralSettings.h`](../include/GeneralSettings.h):
   ```cpp
   #define FIRMWARE_VERSION_MAJOR 2
   #define FIRMWARE_VERSION_MINOR 4
   #define FIRMWARE_VERSION_PATCH 3
   ```
2. *(Optional, recommended)* **Add curated release notes** in [`RELEASE_NOTES.md`](../RELEASE_NOTES.md) under a matching `## vX.Y.Z` heading. If omitted, the workflow automatically lists commit subjects since the previous `v*` tag.
3. **Merge or push to `main`.**

That's it. Everything below happens automatically in GitHub Actions.

---

## What Runs Automatically on `main`

The workflow [`.github/workflows/release.yml`](../.github/workflows/release.yml) (with helper [`.github/scripts/release_helper.py`](../.github/scripts/release_helper.py)) runs only on `livegrid/OpenMatrix`:

### On every push to `main`
1. **Build verification (`build` job):**
   - Compiles **`livegrid-78x78-upcycled`** (`-DPANEL_UPCYCLED=1`, LittleFS from `data/`) and **`livegrid-64x64-original`** (`-DPANEL_ORIGINAL=1`, LittleFS from `data64/`).
   - Builds `merged-firmware.bin` for both targets via `esptool --chip esp32s3 merge_bin`.
   - Uploads the packaged binaries as a 14-day GitHub Actions artifact.
2. **Private mirror sync (`sync-private` job):**
   - Merges `livegrid/OpenMatrix` `main` into **`livegrid/Private-OpenMatrix`** (preserving any private commits and backfilling missing `vX.Y.Z` tags).

### Additionally, when `vX.Y.Z` does not yet exist as a tag
3. **GitHub Release (`publish-release` job):**
   - Creates `LiveGrid vX.Y.Z` on `livegrid/OpenMatrix` with `livegrid-78x78-upcycled-vX.Y.Z.bin` and `livegrid-64x64-original-vX.Y.Z.bin`.
4. **Web Installer (`update-web-installer` job):**
   - Updates `firmware7878/`, `firmware6464/`, `manifest7878.json`, `manifest6464.json`, and `index.html` in **`livegrid/Livegrid-Web-Installer`** (`main`, deployed automatically to https://livegrid.github.io/Livegrid-Web-Installer/).
5. **Docs & Changelog (`update-docs` job):**
   - Updates download links and prepends the new `## vX.Y.Z` entry in `docs/update.md` and `docs/changelog.md` of **`livegrid/livegrid.github.io`**, runs `mkdocs build`, pushes `master`, and deploys `gh-pages` via `mkdocs gh-deploy --force` (live at https://livegrid.github.io/).

---

## Notes for Developers & AI Agents

- **Linux CI is case-sensitive:** Always match exact header filename casing in `#include` directives (e.g. `<SCD40.h>`, `"Fastnoise.h"`), even though macOS/Windows local builds ignore case.
- **Panel selection macros:** Keep the `#if !defined(PANEL_AURA) && !defined(PANEL_UPCYCLED) && !defined(PANEL_ORIGINAL)` guard in `include/GeneralSettings.h` intact so PlatformIO release environments (`livegrid-78x78-upcycled`, `livegrid-64x64-original`) can override panel selection via `build_flags`.
- **Re-running a release:** Use **Actions → Build & Release LiveGrid Firmware → Run workflow** with `force_release: true` (and optional `release_notes`) to re-publish an existing tag's assets and downstream repos.
- **Required GitHub Actions secret:** Repository secret `RELEASE_TOKEN` on `livegrid/OpenMatrix` must be a Fine-Grained PAT owned by the `livegrid` org with **Contents: Read and write** and **Workflows: Read and write** on:
  - `livegrid/Private-OpenMatrix`
  - `livegrid/Livegrid-Web-Installer`
  - `livegrid/livegrid.github.io`
