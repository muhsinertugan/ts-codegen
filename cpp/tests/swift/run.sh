#!/usr/bin/env bash
# Generates Swift for the test fixtures, compiles it with main.swift, and runs
# the shared payload cases. Usage: run.sh <codegen_cli> <work dir>
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE/../../.."
CODEGEN="$1"
WORK="$2"
rm -rf "${WORK:?}/swift"
mkdir -p "$WORK/swift"
"$CODEGEN" --out "$WORK/cpp" --swift-out "$WORK/swift" \
  "$ROOT/cpp/tests/fixtures/ts-features.ts" "$ROOT/cpp/tests/fixtures/bridging-edge-cases.ts" \
  "$ROOT/ts/src/models/catalog.ts" >/dev/null
swiftc -warnings-as-errors -O "$WORK"/swift/*.swift "$HERE/main.swift" -o "$WORK/swift-parity" 2>&1
"$WORK/swift-parity" "$ROOT/cpp/tests/fixtures/payloads/cases.json"
