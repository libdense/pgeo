#!/usr/bin/env bash
set -euo pipefail

PREFIX="${PREFIX:-$HOME/.local}"
BINDIR="$PREFIX/bin"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

mkdir -p "$BINDIR"
make -C "$SCRIPT_DIR" cpu wasm
install -m 0755 "$SCRIPT_DIR/bin/pgeo" "$BINDIR/pgeo"
echo "Installed pgeo to $BINDIR/pgeo"
