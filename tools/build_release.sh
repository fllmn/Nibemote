#!/usr/bin/env bash
# Build distributable firmware binaries with DUMMY wifi credentials, assemble
# versioned assets into dist/<version>/ (binaries, ESP Web Tools manifests,
# rendered release notes), then restore the real secrets and recompile so the
# local OTA build cache matches the developer's own network again. Local only:
# tagging, pushing and `gh release create` are left to the operator (commands
# printed at the end). .github/workflows/publish-pages.yml turns these assets
# into the browser install page on GitHub Pages.
#
# Usage: tools/build_release.sh vX.Y.Z    (or: make release VERSION=vX.Y.Z)
# Run `make gate` first — this target does not re-run it. Requires a clean
# working tree so the binaries can be tied to a commit (recorded in
# dist/<version>/BUILD-INFO.txt).
#
# CI=1 mode (used by .github/workflows/release.yml): no developer secrets
# exist on the runner, so the local secret restore and the final recompile
# are skipped; the EXIT trap still removes the dummy secrets file created
# here. The workflow writes dummy credentials before `make gate` via
# tools/write_dummy_secrets.sh, which this script also uses.

set -euo pipefail
cd "$(dirname "$0")/.."

VERSION="${1:?usage: build_release.sh vX.Y.Z}"
ESPHOME=.venv/bin/esphome
PY=.venv/bin/python
REPO_URL="${REPO_URL:-https://github.com/fllmn/Nibemote}"  # manifest release_url; set empty to omit
SECRETS=configs/secrets.yaml
CONFIGS="nibemote-display nibemote-roomunit"
DIST="dist/$VERSION"

if [ -n "$(git status --porcelain)" ]; then
  echo "refusing: working tree is dirty; commit first so binaries match a commit" >&2
  exit 1
fi

BACKUP_FILE=$(mktemp)
HAD_SECRETS=0
CREATED_SECRETS=0
if [ -f "$SECRETS" ]; then
  cp "$SECRETS" "$BACKUP_FILE"
  HAD_SECRETS=1
else
  CREATED_SECRETS=1
fi

cleanup() {
  if [ "$HAD_SECRETS" = 1 ] && [ -f "$BACKUP_FILE" ]; then
    cp "$BACKUP_FILE" "$SECRETS" && echo "== restored $SECRETS"
  elif [ "$CREATED_SECRETS" = 1 ]; then
    rm -f "$SECRETS" && echo "== removed dummy $SECRETS (no real file existed)"
  fi
  rm -f "$BACKUP_FILE"
}
trap cleanup EXIT

echo "== release $VERSION from commit $(git rev-parse --short HEAD)"

# 1. dummy credentials, so downloaders' devices fall back to the
#    '<name> Fallback' AP + captive portal instead of joining a stranger's wifi
tools/write_dummy_secrets.sh
echo "== real credentials backed up to $BACKUP_FILE (if any existed)"

# 2. build both device profiles with the dummy credentials
for c in $CONFIGS; do
  echo "== compile $c (dummy credentials)"
  $ESPHOME compile "configs/$c.yaml"
done

# 3. assemble versioned assets + build info
mkdir -p "$DIST"
for c in $CONFIGS; do
  b="configs/.esphome/build/$c/build"
  cp "$b/firmware.factory.bin" "$DIST/$c-$VERSION.factory.bin"
  cp "$b/firmware.ota.bin"    "$DIST/$c-$VERSION.ota.bin"
done

# rendered release notes: embedded in each manifest's ota.summary and attached
# as an asset (release.yml renders the release body separately, same template)
NOTES="$DIST/RELEASE-NOTES.md"
if [ -f docs/release-notes.md ]; then
  sed -e "s|{{VERSION}}|$VERSION|g" \
      -e "s|{{COMMIT}}|$(git rev-parse --short HEAD)|g" \
      docs/release-notes.md > "$NOTES"
else
  NOTES=""
fi

# ESP Web Tools manifests, one per profile: both are ESP32-S3 and builds are
# selected by chipFamily, so the profiles cannot share a manifest. Paths are
# bare file names — valid next to the binaries both here and on Pages.
manifest_args=(--version "$VERSION" --dist "$DIST")
for c in $CONFIGS; do manifest_args+=(--config "$c"); done
[ -n "$REPO_URL" ] && manifest_args+=(--release-url "$REPO_URL/releases/tag/$VERSION")
[ -n "$NOTES" ] && manifest_args+=(--summary-file "$NOTES")
"$PY" tools/write_manifest.py "${manifest_args[@]}"

{
  echo "version: $VERSION"
  echo "commit: $(git rev-parse HEAD)"
  echo "built: $(date -Iseconds)"
  echo "esphome: $($ESPHOME version)"
  echo "configs: $CONFIGS"
  echo "credentials: dummy (devices boot into the '<name> Fallback' AP + captive portal)"
  echo "web: ESP Web Tools manifests (<config>.manifest.json) for browser USB flashing;"
  echo "  install page static/index.html, deployed by publish-pages.yml to GitHub Pages"
  echo "safety: both profiles boot UNARMED (restore_mode ALWAYS_OFF); the arm switch is the"
  echo "  kill switch. Heating is safety-critical — read docs/bring-up.md before connecting."
  echo "  Hardware: Waveshare ESP32-S3-Relay-1CH, 10k pull-down on GPIO21 mandatory."
} > "$DIST/BUILD-INFO.txt"

if [ "${CI:-0}" = "1" ]; then
  # CI runner: no developer secrets exist here. The EXIT trap removes the
  # dummy secrets file this script created; skip the local restore/recompile.
  echo "== CI mode: skipping local secret restore and recompile"
  echo "== assets in $DIST:"
  ls -la "$DIST"
  exit 0
fi

# 4. restore the real credentials and recompile, so the local OTA build cache
#    holds the developer's own binaries again (a dummy build must never be
#    flashed to the developer's own device by accident)
cleanup
trap - EXIT
HAD_SECRETS=0
for c in $CONFIGS; do
  echo "== recompile $c (real credentials — restores the local OTA cache)"
  $ESPHOME compile "configs/$c.yaml"
done

echo
echo "== assets in $DIST:"
ls -la "$DIST"
echo
echo "== next steps (operator runs these — not part of this target):"
echo "   git tag $VERSION && git push origin $VERSION"
echo "   gh release create $VERSION --title \"$VERSION\" --generate-notes $DIST/*"
echo "   (binaries + manifests + BUILD-INFO.txt + RELEASE-NOTES.md; add the safety notes from docs/bring-up.md)"
echo "   publish-pages.yml then deploys the browser install page (workflow_run on release)"
