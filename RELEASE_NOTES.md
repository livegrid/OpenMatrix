# Release Notes

Add a `## vX.Y.Z` section here before bumping `FIRMWARE_VERSION_*` in `include/GeneralSettings.h` if you want custom curated notes for GitHub Releases and `livegrid.github.io/changelog/`. If omitted, the release workflow automatically lists commits since the previous release tag.

## v2.4.5

- **Native Home Assistant 1-click auto-discovery:** LiveGrid now advertises via mDNS (`_esphomelib._tcp`) and implements the ESPHome Native API on TCP port `6053`, so Home Assistant detects it automatically on the local network with no MQTT broker or manual configuration required.
- **Full native Home Assistant controls & sensors:** Exposes the display light (power, brightness, mode/effect picker), mode/effect/GIF/text-size selectors, display text input, auto-brightness / dark-auto-power / show-text switches, temperature / humidity / CO2 / ambient light sensors, and Aquarium Demo / Restart buttons.
- **Web UI & stability improvements:** Clarified in Settings that Home Assistant detects the device natively (making MQTT optional), made status badges reactive, and added cross-core state locking for display, effect, GIF, and text updates.

## v2.4.2

- **Full-palette sea turtles:** Turtles now sample across the full 0–255 color wheel like Fish, Squid, Octopus, Snake, and Starfish while preserving cohesive shell, rim, and flipper contrast.
- **Automated release pipeline:** Added dual-target PlatformIO build environments (`livegrid-78x78-upcycled` and `livegrid-64x64-original`) and a GitHub Actions workflow to build, publish GitHub Releases, sync `private-openmatrix`, and update the Web Installer and docs automatically.
