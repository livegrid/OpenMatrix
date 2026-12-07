# Agent Guide — OpenMatrix / LiveGrid

## Automated Releases
Firmware releases are automated via GitHub Actions ([`.github/workflows/release.yml`](.github/workflows/release.yml)). See **[`docs/RELEASING.md`](docs/RELEASING.md)** for full details.

- **To ship a new release:** Bump `FIRMWARE_VERSION_MAJOR/MINOR/PATCH` in [`include/GeneralSettings.h`](include/GeneralSettings.h), optionally add a `## vX.Y.Z` section to [`RELEASE_NOTES.md`](RELEASE_NOTES.md), and merge to `main`.
- **Do not** manually upload GitHub Release binaries or manually push version updates to `livegrid/Private-OpenMatrix`, `livegrid/Livegrid-Web-Installer`, or `livegrid/livegrid.github.io` — merging to `main` builds both `78×78` and `64×64` variants and updates all 4 repos automatically.
- **Linux case sensitivity:** CI builds on Ubuntu (`ubuntu-latest`); always match exact `#include` filename casing.
- **Dual build targets:** Release builds use `pio run -e livegrid-78x78-upcycled` (`data/`) and `pio run -e livegrid-64x64-original` (`data64/`); keep the `#if !defined(PANEL_*)` guard in `include/GeneralSettings.h` intact.
