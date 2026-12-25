#!/usr/bin/env python3
"""Generate ESP Web Tools manifests for the release assets in dist/<version>/.

One manifest per device profile: builds are selected by chipFamily, and both
profiles target the ESP32-S3, so a single combined manifest could not
distinguish them (each profile gets its own install button on the page).

The field set mirrors what esphome/build-action emits for the esphome/firmware
releases: name/version/home_assistant_domain/new_install_prompt_erase at the
top, one build whose parts flash the merged factory image at offset 0, and an
ota block carrying hashes plus the rendered release notes. The part
md5/sha256 and ota sha256 fields are not listed in the published JSON schema
but are allowed (additionalProperties is unrestricted) and ignored by tools
that do not know them.

Paths inside the manifest are bare file names: the manifest sits next to the
binaries both as a release asset and on the Pages site assembled by
publish-pages.yml, so relative resolution works in both places. The manifest
"name" equals the esphome device name (the configs' `name` substitution), which
is what ESP Web Tools compares against the name reported by the device.

Standalone usage (also how build_release.sh invokes it):

    tools/write_manifest.py --version v0.1.0 --dist dist/v0.1.0 \
        --release-url https://github.com/fllmn/Nibemote/releases/tag/v0.1.0 \
        --summary-file dist/v0.1.0/RELEASE-NOTES.md
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

SCHEMA_URL = "https://esphome.github.io/esp-web-tools/manifest.schema.json"
DEFAULT_CONFIGS = ["nibemote-display", "nibemote-roomunit"]
DEFAULT_CHIP_FAMILY = "ESP32-S3"  # both profiles: board esp32-s3-devkitc-1


def hashes(path):
    """Return (md5, sha256) hex digests of a file, read in chunks."""
    md5 = hashlib.md5(usedforsecurity=False)  # integrity tag, not a security use
    sha256 = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            md5.update(chunk)
            sha256.update(chunk)
    return md5.hexdigest(), sha256.hexdigest()


def write_manifest(dist, config, version, chip_family, release_url, summary):
    factory = dist / f"{config}-{version}.factory.bin"
    ota = dist / f"{config}-{version}.ota.bin"
    for asset in (factory, ota):
        if not asset.is_file():
            sys.exit(f"error: missing release asset {asset} — compile first")

    factory_md5, factory_sha256 = hashes(factory)
    ota_md5, ota_sha256 = hashes(ota)

    ota_entry = {"path": ota.name, "md5": ota_md5, "sha256": ota_sha256}
    if summary is not None:
        ota_entry["summary"] = summary
    if release_url:
        ota_entry["release_url"] = release_url

    manifest = {
        "$schema": SCHEMA_URL,
        "name": config,
        "version": version,
        "home_assistant_domain": "esphome",
        "new_install_prompt_erase": True,
        "builds": [
            {
                "chipFamily": chip_family,
                "parts": [
                    {
                        "path": factory.name,
                        "offset": 0,
                        "md5": factory_md5,
                        "sha256": factory_sha256,
                    }
                ],
                "ota": ota_entry,
            }
        ],
    }

    out = dist / f"{config}.manifest.json"
    out.write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"wrote {out}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="release tag, e.g. v0.1.0")
    parser.add_argument("--dist", required=True, type=Path, help="dist/<version> directory")
    parser.add_argument(
        "--config",
        action="append",
        dest="configs",
        help="device profile to generate for (repeatable; default: both)",
    )
    parser.add_argument("--chip-family", default=DEFAULT_CHIP_FAMILY)
    parser.add_argument("--release-url", help="release page URL, embedded in ota.release_url")
    parser.add_argument(
        "--summary-file",
        type=Path,
        help="rendered release notes, embedded verbatim in ota.summary",
    )
    args = parser.parse_args()

    summary = args.summary_file.read_text() if args.summary_file else None
    for config in args.configs or DEFAULT_CONFIGS:
        write_manifest(
            args.dist, config, args.version, args.chip_family, args.release_url, summary
        )


if __name__ == "__main__":
    main()
