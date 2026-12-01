#!/usr/bin/env python3
"""Helper utilities for the LiveGrid / OpenMatrix automated release workflow.

Subcommands:
  version          Extract MAJOR.MINOR.PATCH from include/GeneralSettings.h.
  release-notes    Render GitHub Release markdown body from git commits or custom notes.
  update-installer Update Livegrid-Web-Installer manifests and index.html.
  update-docs      Update livegrid.github.io docs/update.md and docs/changelog.md.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path


def extract_version(settings_path: Path) -> str:
    text = settings_path.read_text(encoding="utf-8")
    parts: dict[str, str] = {}
    for key in ("MAJOR", "MINOR", "PATCH"):
        m = re.search(rf"^\s*#define\s+FIRMWARE_VERSION_{key}\s+(\d+)", text, re.M)
        if not m:
            raise SystemExit(f"Could not find FIRMWARE_VERSION_{key} in {settings_path}")
        parts[key] = m.group(1)
    return f"{parts['MAJOR']}.{parts['MINOR']}.{parts['PATCH']}"


def collect_commit_bullets(repo_dir: Path, prev_tag: str | None) -> list[str]:
    rev_range = f"{prev_tag}..HEAD" if prev_tag else "HEAD"
    cmd = ["git", "-C", str(repo_dir), "log", rev_range, "--no-merges", "--pretty=format:%s"]
    out = subprocess.check_output(cmd, text=True).strip()
    bullets: list[str] = []
    for line in out.splitlines():
        msg = line.strip()
        if not msg:
            continue
        bullets.append(f"- {msg}")
    return bullets


def load_curated_notes(notes_file: Path | None, version: str) -> str | None:
    if not notes_file or not notes_file.is_file():
        return None
    text = notes_file.read_text(encoding="utf-8").strip()
    if not text:
        return None
    # Match a section headed `## v<version>` (optionally followed by ` — ...`).
    pattern = re.compile(
        rf"^##\s+v{re.escape(version)}\b[^\n]*\n(.*?)(?=^##\s+v\d|\Z)",
        re.M | re.S,
    )
    m = pattern.search(text)
    if m and m.group(1).strip():
        return m.group(1).strip()
    return None


def build_changes_section(
    version: str,
    prev_tag: str | None,
    repo_dir: Path,
    custom_notes: str | None,
    notes_file: Path | None,
) -> str:
    if custom_notes and custom_notes.strip():
        return custom_notes.strip()
    curated = load_curated_notes(notes_file, version)
    if curated:
        return curated
    bullets = collect_commit_bullets(repo_dir, prev_tag)
    if bullets:
        return "\n".join(bullets)
    return f"- Maintenance release v{version}."


def cmd_version(args: argparse.Namespace) -> None:
    print(extract_version(Path(args.settings)))


def cmd_release_notes(args: argparse.Namespace) -> None:
    version = args.version
    prev_tag = args.prev_tag or None
    changes = build_changes_section(
        version=version,
        prev_tag=prev_tag,
        repo_dir=Path(args.repo),
        custom_notes=args.notes,
        notes_file=Path(args.notes_file) if args.notes_file else None,
    )
    since = f" (since {prev_tag})" if prev_tag else ""
    body = f"""# LiveGrid / OpenMatrix v{version}

Pre-built firmware binaries for **78×78 (Upcycled MBI5153)** and **64×64 (Original HUB75)** LiveGrid units.

> **Which file do I download?**
> - **`livegrid-78x78-upcycled-v{version}.bin`** — Upcycled 78×78 LED panel units
> - **`livegrid-64x64-original-v{version}.bin`** — Standard 64×64 HUB75 LED panel units
>
> Flash via the Web App (`Settings → Firmware Update → Go to Updater`) or via USB using the [LiveGrid Web Installer](https://livegrid.github.io/Livegrid-Web-Installer/).

---

## What's New in v{version}{since}

{changes}
"""
    if args.output:
        Path(args.output).write_text(body, encoding="utf-8")
    else:
        sys.stdout.write(body)


def cmd_update_installer(args: argparse.Namespace) -> None:
    installer_dir = Path(args.installer_dir)
    version = args.version

    for manifest_name in ("manifest7878.json", "manifest6464.json"):
        manifest_path = installer_dir / manifest_name
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
        data["version"] = version
        manifest_path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")

    index_path = installer_dir / "index.html"
    html = index_path.read_text(encoding="utf-8")
    updated_html, count = re.subn(
        r'(<span\s+id="firmware-version">)v?[^<]+(</span>)',
        rf"\g<1>v{version}\g<2>",
        html,
    )
    if count == 0:
        raise SystemExit(f'Could not find <span id="firmware-version"> in {index_path}')
    index_path.write_text(updated_html, encoding="utf-8")


def replace_firmware_links(text: str, version: str) -> str:
    # Update GitHub release download URLs for both panel variants.
    text = re.sub(
        r"https://github\.com/livegrid/OpenMatrix/releases/download/v\d+\.\d+\.\d+/livegrid-78x78-upcycled-v\d+\.\d+\.\d+\.bin",
        f"https://github.com/livegrid/OpenMatrix/releases/download/v{version}/livegrid-78x78-upcycled-v{version}.bin",
        text,
    )
    text = re.sub(
        r"https://github\.com/livegrid/OpenMatrix/releases/download/v\d+\.\d+\.\d+/livegrid-64x64-original-v\d+\.\d+\.\d+\.bin",
        f"https://github.com/livegrid/OpenMatrix/releases/download/v{version}/livegrid-64x64-original-v{version}.bin",
        text,
    )
    return text


def cmd_update_docs(args: argparse.Namespace) -> None:
    docs_repo = Path(args.docs_dir)
    version = args.version
    prev_tag = args.prev_tag or None
    changes = build_changes_section(
        version=version,
        prev_tag=prev_tag,
        repo_dir=Path(args.repo),
        custom_notes=args.notes,
        notes_file=Path(args.notes_file) if args.notes_file else None,
    )

    # 1. docs/update.md
    update_md = docs_repo / "docs" / "update.md"
    utext = update_md.read_text(encoding="utf-8")
    utext = replace_firmware_links(utext, version)
    utext = re.sub(r"(\*\(latest:\s+\*\*)v\d+\.\d+\.\d+(\*\*)", rf"\g<1>v{version}\g<2>", utext)
    utext = re.sub(r"(\[Download )v\d+\.\d+\.\d+( for 78×78 \(\.bin\)\])", rf"\g<1>v{version}\g<2>", utext)
    utext = re.sub(r"(\[Download )v\d+\.\d+\.\d+( for 64×64 \(\.bin\)\])", rf"\g<1>v{version}\g<2>", utext)
    utext = re.sub(
        r"(currently shipping \*\*)v\d+\.\d+\.\d+(\*\*)",
        rf"\g<1>v{version}\g<2>",
        utext,
    )
    update_md.write_text(utext, encoding="utf-8")

    # 2. docs/changelog.md
    changelog_md = docs_repo / "docs" / "changelog.md"
    ctext = changelog_md.read_text(encoding="utf-8")

    # Split at the first horizontal rule `---` so we only update header download links
    # without altering historical version headings below.
    if "\n---\n" in ctext:
        header, rest = ctext.split("\n---\n", 1)
    else:
        header, rest = ctext, ""

    header = replace_firmware_links(header, version)
    header = re.sub(r"(or download \*\*)v\d+\.\d+\.\d+(\*\* directly below:)", rf"\g<1>v{version}\g<2>", header)
    header = re.sub(r"(\[Download )v\d+\.\d+\.\d+( \(\.bin\)\])", rf"\g<1>v{version}\g<2>", header)

    # Insert new version section if not already present.
    if not re.search(rf"^##\s+v{re.escape(version)}\b", rest, re.M):
        new_section = f"\n## v{version}\n\n{changes}\n\n---\n\n"
        rest = new_section + rest.lstrip("\n")

    changelog_md.write_text(header + "\n---\n" + rest, encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description="LiveGrid release automation helpers")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_ver = sub.add_parser("version")
    p_ver.add_argument("--settings", default="include/GeneralSettings.h")
    p_ver.set_defaults(func=cmd_version)

    p_notes = sub.add_parser("release-notes")
    p_notes.add_argument("--version", required=True)
    p_notes.add_argument("--prev-tag", default="")
    p_notes.add_argument("--repo", default=".")
    p_notes.add_argument("--notes", default="")
    p_notes.add_argument("--notes-file", default="RELEASE_NOTES.md")
    p_notes.add_argument("--output", default="")
    p_notes.set_defaults(func=cmd_release_notes)

    p_inst = sub.add_parser("update-installer")
    p_inst.add_argument("--installer-dir", required=True)
    p_inst.add_argument("--version", required=True)
    p_inst.set_defaults(func=cmd_update_installer)

    p_docs = sub.add_parser("update-docs")
    p_docs.add_argument("--docs-dir", required=True)
    p_docs.add_argument("--version", required=True)
    p_docs.add_argument("--prev-tag", default="")
    p_docs.add_argument("--repo", default=".")
    p_docs.add_argument("--notes", default="")
    p_docs.add_argument("--notes-file", default="RELEASE_NOTES.md")
    p_docs.set_defaults(func=cmd_update_docs)

    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
