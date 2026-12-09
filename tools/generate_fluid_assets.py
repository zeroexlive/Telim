#!/usr/bin/env python3
"""Generate Telim's embedded Fluid asset table from the Fluid Native Asset
Pack v2 copy in the workspace.

The pack's PNGs are binary and the snapshot push carries UTF-8 text only,
so the pack cannot ship as files in the repo. Instead this script embeds a
curated subset of the pack's PNGs as base64 text in a generated C++ header
(`src/ui/fluid_assets_data.h`), which IS text and travels with the repo.
A fresh clone gets the icons with no extra step; the pack copy in the
workspace is only needed to REGENERATE the table (e.g. after a pack update).

Curated subset (all verified against assets/manifest.json v2.0):
  - UI icons: 32px PNG, light + dark, all 162 manifest ids. 32px is the
    single embedded raster size; the loader downscales it into 14-24px
    slots (downscaling stays crisp; upscaling would not).
  - File types: 32px PNG, light + dark, all 36 manifest extensions.
  - Empty states: 1x PNG (320x220), light + dark, all 12 ids. The @2x
    variants are skipped: 1x downscaled to the ~160-200px display size
    is crisp, and @2x would double the table for no visible gain.
  - Wallpapers: PNG, light + dark, all 4 designs (1600x1000).
  - Brand: fluid-{48,64,128,256}.png (app/window icon sizes).
  - Tray: 24px PNG, dark-ink + light-ink, all 4 states.
  - Empty-state strings: en + fa JSON (title/description/cta per id).

NOT embedded (and why):
  - SVGs: nothing in the app rasterises SVG (no rsvg-convert, inkscape
    or cairosvg on the build machine), so vendoring them would be dead
    weight. The pack copy in the workspace remains the SVG source.
  - Taskbar ICOs / taskbar PNGs: Windows-only; Telim has no Windows
    taskbar code in this tranche. Deferred, not dropped.
  - Icon sizes other than 32px: the loader picks 32px for every slot.
  - Empty-state @2x PNGs: see above.

Usage:
    python3 tools/generate_fluid_assets.py [--pack DIR] [--out FILE]
Defaults: pack = ~/workspace/telim-design/fluid-v2,
          out  = <repo>/src/ui/fluid_assets_data.h (this script lives in
          <repo>/tools, so the repo root is its parent).

Fails loudly (non-zero exit) when the pack is missing, the manifest
version is not 2.0, or any expected file is absent. It never writes a
partial table. This script is build-time only; nothing in it runs in
the app.
"""

import base64
import hashlib
import json
import os
import sys

MANIFEST_VERSION = "2.0"

# (key prefix, manifest list key, png template, sizes)
ICON_SIZE = 32
FILETYPE_SIZE = 32
BRAND_SIZES = [48, 64, 128, 256]
TRAY_SIZE = 24
TRAY_INKS = ["dark-ink", "light-ink"]
TRAY_STATES = ["normal", "unread", "muted", "offline"]


def fail(msg):
    print("generate_fluid_assets: ERROR: " + msg, file=sys.stderr)
    sys.exit(1)


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def b64(data):
    return base64.b64encode(data).decode("ascii")


def wrap(s, width=100):
    return "\n".join(s[i:i + width] for i in range(0, len(s), width))


def cpp_str(s):
    out = []
    for ch in s:
        if ch == '"':
            out.append('\\"')
        elif ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ord(ch) < 0x20:
            out.append("\\x%02x" % ord(ch))
        else:
            out.append(ch)
    return '"' + "".join(out) + '"'


def main():
    import argparse

    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--pack",
                    default=os.path.expanduser("~/workspace/telim-design/fluid-v2"))
    ap.add_argument("--out", default=None)
    args = ap.parse_args()

    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_path = args.out or os.path.join(repo, "src", "ui", "fluid_assets_data.h")
    pack = args.pack

    manifest_path = os.path.join(pack, "assets", "manifest.json")
    if not os.path.isfile(manifest_path):
        fail("manifest not found at %s (is the pack unpacked there?)" % manifest_path)
    with open(manifest_path, "r", encoding="utf-8") as f:
        manifest = json.load(f)
    version = str(manifest.get("version", ""))
    if version != MANIFEST_VERSION:
        fail("manifest version %r, expected %r" % (version, MANIFEST_VERSION))
    manifest_sha = hashlib.sha256(read_bytes(manifest_path)).hexdigest()

    assets = os.path.join(pack, "assets")

    def need(rel):
        p = os.path.join(assets, rel)
        if not os.path.isfile(p):
            fail("expected pack file missing: %s" % p)
        return p

    entries = []  # (key, base64)
    icon_names = [i["id"] for i in manifest["icons"]]
    filetypes = list(manifest["filetypes"])
    wallpapers = list(manifest["wallpapers"])
    empty_ids = list(manifest["empty_states"])

    for theme in ("light", "dark"):
        for name in icon_names:
            p = need("icons/png/%s/%d/%s.png" % (theme, ICON_SIZE, name))
            entries.append(("icon:%s:%s" % (theme, name), b64(read_bytes(p))))
        for ext in filetypes:
            p = need("filetypes/png/%s/%d/%s.png" % (theme, FILETYPE_SIZE, ext))
            entries.append(("filetype:%s:%s" % (theme, ext), b64(read_bytes(p))))
        for eid in empty_ids:
            p = need("empty-states/png/%s/%s.png" % (theme, eid))
            entries.append(("empty:%s:%s" % (theme, eid), b64(read_bytes(p))))
        for wid in wallpapers:
            p = need("wallpapers/png/%s/%s.png" % (theme, wid))
            entries.append(("wallpaper:%s:%s" % (theme, wid), b64(read_bytes(p))))
    for size in BRAND_SIZES:
        p = need("brand/png/fluid-%d.png" % size)
        entries.append(("brand:%d" % size, b64(read_bytes(p))))
    for ink in TRAY_INKS:
        for state in TRAY_STATES:
            p = need("tray/png/%s/%d/%s.png" % (ink, TRAY_SIZE, state))
            entries.append(("tray:%s:%s" % (ink, state), b64(read_bytes(p))))

    # Empty-state strings (en + fa). The JSON files are text; embed as-is.
    strings = {}
    for lang in ("en", "fa"):
        sp = os.path.join(assets, "empty-states", "strings.%s.json" % lang)
        if not os.path.isfile(sp):
            fail("expected strings file missing: %s" % sp)
        with open(sp, "r", encoding="utf-8") as f:
            data = json.load(f)
        for eid in empty_ids:
            if eid not in data:
                fail("strings.%s.json has no entry for %r" % (lang, eid))
        strings[lang] = data

    entries.sort(key=lambda kv: kv[0])
    total_raw = sum(len(base64.b64decode(b)) for _, b in entries)
    total_b64 = sum(len(b) for _, b in entries)

    lines = []
    lines.append("// Generated by tools/generate_fluid_assets.py — DO NOT EDIT.")
    lines.append("// Source: Fluid Native Asset Pack v2 (manifest %s, sha256 %s)." % (
        MANIFEST_VERSION, manifest_sha))
    lines.append("// Regenerate with: python3 tools/generate_fluid_assets.py")
    lines.append("// The pack copy lives in the workspace, not in this repo; this")
    lines.append("// table is the repo's copy of the curated subset (see the script")
    lines.append("// header for exactly what is embedded and what is left out).")
    lines.append("#pragma once")
    lines.append("")
    lines.append("#include <cstddef>")
    lines.append("")
    lines.append("namespace telim::fluid_assets::embedded {")
    lines.append("")
    lines.append("// One base64 PNG per asset. Key format: kind:theme:name")
    lines.append("// (kind = icon | filetype | empty | wallpaper | brand | tray).")
    lines.append("// brand keys are \"brand:<size>\"; tray keys \"tray:<ink>:<state>\".")
    lines.append("struct Entry { const char *key; const char *b64; };")
    lines.append("")
    lines.append("inline constexpr int kEntryCount = %d;" % len(entries))
    lines.append("inline constexpr int kIconCount = %d;" % len(icon_names))
    lines.append("inline constexpr int kIconSize = %d;" % ICON_SIZE)
    lines.append("inline constexpr int kFiletypeSize = %d;" % FILETYPE_SIZE)
    lines.append("inline constexpr int kTraySize = %d;" % TRAY_SIZE)
    lines.append("inline constexpr const char *kManifestVersion = \"%s\";" % MANIFEST_VERSION)
    lines.append("inline constexpr const char *kManifestSha256 = \"%s\";" % manifest_sha)
    lines.append("")
    lines.append("inline constexpr const char *kIconNames[] = {")
    for name in icon_names:
        lines.append("    %s," % cpp_str(name))
    lines.append("};")
    lines.append("")
    lines.append("inline constexpr const char *kFiletypes[] = {")
    for ext in filetypes:
        lines.append("    %s," % cpp_str(ext))
    lines.append("};")
    lines.append("")
    lines.append("inline constexpr const char *kWallpapers[] = {")
    for wid in wallpapers:
        lines.append("    %s," % cpp_str(wid))
    lines.append("};")
    lines.append("")
    lines.append("inline constexpr const char *kEmptyStates[] = {")
    for eid in empty_ids:
        lines.append("    %s," % cpp_str(eid))
    lines.append("};")
    lines.append("")
    lines.append("inline constexpr const char *kTrayStates[] = {")
    for state in TRAY_STATES:
        lines.append("    %s," % cpp_str(state))
    lines.append("};")
    lines.append("")
    lines.append("// title, description, cta per empty-state id, en then fa.")
    lines.append("struct EmptyText { const char *id; const char *title;")
    lines.append("    const char *description; const char *cta; };")
    for lang in ("en", "fa"):
        lines.append("inline constexpr EmptyText kEmptyText%s[] = {" % lang.upper())
        for eid in empty_ids:
            d = strings[lang][eid]
            lines.append("    { %s, %s, %s, %s }," % (
                cpp_str(eid), cpp_str(d.get("title", "")),
                cpp_str(d.get("description", "")), cpp_str(d.get("cta", ""))))
        lines.append("};")
    lines.append("")
    lines.append("inline constexpr Entry kEntries[] = {")
    for key, data in entries:
        lines.append("    { %s," % cpp_str(key))
        for chunk in wrap(data).split("\n"):
            lines.append("      %s" % cpp_str(chunk))
        lines[-1] += " },"
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace telim::fluid_assets::embedded")
    lines.append("")

    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("generate_fluid_assets: %d entries, %d icons, %d filetypes, "
          "%d empty states, %d wallpapers" % (
              len(entries), len(icon_names), len(filetypes),
              len(empty_ids), len(wallpapers)))
    print("generate_fluid_assets: raw PNG %d bytes, base64 %d bytes -> %s" % (
        total_raw, total_b64, out_path))


if __name__ == "__main__":
    main()
