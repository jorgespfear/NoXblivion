#!/usr/bin/env bash
# NoXblivion updater: downloads the newest version, builds it with your own default.xex and sends it to the console over Wi-Fi.
#
#   ./update.sh [/path/to/default.xex] [--console IP] [--code CODE] [--check] [--force]
set -euo pipefail
export LC_ALL=${LC_ALL:-C.UTF-8}
AQUI=$(cd "$(dirname "$0")" && pwd)
command -v python3 >/dev/null || { echo "ERROR: python3 is missing. Run the installer first (install.sh / NoXblivion-Installer.bat)." >&2; exit 1; }
exec python3 -I "$AQUI/tools/nox_update.py" "$@"
