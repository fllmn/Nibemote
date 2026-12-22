#!/usr/bin/env bash
# Write dummy wifi credentials to configs/secrets.yaml (gitignored) so builds
# boot into the '<name> Fallback' AP + captive portal instead of joining a real
# network. Single source of truth for the dummy values: used by the CI
# workflows (before `make gate`, whose validate step needs secrets to exist)
# and by tools/build_release.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
cat > configs/secrets.yaml <<'EOF'
wifi_ssid: "release-dummy-invalid"
wifi_password: "release-dummy-invalid"
EOF
echo "wrote dummy credentials to configs/secrets.yaml"
