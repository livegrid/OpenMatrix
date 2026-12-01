# Release Notes

Add a `## vX.Y.Z` section here before bumping `FIRMWARE_VERSION_*` in `include/GeneralSettings.h` if you want custom curated notes for GitHub Releases and `livegrid.github.io/changelog/`. If omitted, the release workflow automatically lists commits since the previous release tag.

## v2.4.2

- **Full-palette sea turtles:** Turtles now sample across the full 0–255 color wheel like Fish, Squid, Octopus, Snake, and Starfish while preserving cohesive shell, rim, and flipper contrast.
- **Automated release pipeline:** Added dual-target PlatformIO build environments (`livegrid-78x78-upcycled` and `livegrid-64x64-original`) and a GitHub Actions workflow to build, publish GitHub Releases, sync `private-openmatrix`, and update the Web Installer and docs automatically.
