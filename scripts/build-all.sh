#!/bin/bash
# Regression gate: build every registered model; fail if ANY fails.
set -uo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/lib/models.sh"
fail=0
for m in $(model_list); do
    echo "################ build $m ################"
    "$SCRIPT_DIR/build.sh" "$m" || { echo "### FAILED: $m"; fail=1; }
done
if [ "$fail" -ne 0 ]; then
    echo "REGRESSION FAILED: at least one model did not build" >&2
    exit 1
fi
echo "REGRESSION OK: all models built"
