#!/bin/bash
# Build every registered model.  Any failure aborts the whole run: this is the
# regression gate that catches a change to one model breaking another model's
# build (see docs/BUILD-SYSTEM.md).
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/lib/models.sh"

for m in $(model_list); do
    "$SCRIPT_DIR/build.sh" "$m" || { echo "REGRESSION FAIL: $m" >&2; exit 1; }
done
echo "ALL MODELS OK: $(model_list)"
