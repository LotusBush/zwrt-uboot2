#!/bin/bash
# Unified build entry: scripts/build.sh <model> [--publish]
#
#   <model>     one of model_list() in scripts/lib/models.sh
#   --publish   also copy the image to $LL_FIRMWARE/<publish>/ (nginx 8090 root)
#
# Builds only the model's self-contained tree (src/<model>); other models are
# never touched.  Regression gate: scripts/build-all.sh.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$SCRIPT_DIR/lib/models.sh"

MODEL="${1:-}"
[ -n "$MODEL" ] || { echo "usage: $0 <$(model_list | tr ' ' '|')> [--publish]" >&2; exit 2; }
PUBLISH="${2:-}"

SRC="$(model_get "$MODEL" srcdir)"
IMAGE="$(model_get "$MODEL" image)"
PUB="$(model_get "$MODEL" publish)"
LOG="${TMPDIR:-/tmp}/loader-build-$MODEL.log"

echo "=== [$MODEL] $(model_get "$MODEL" name) ==="
make -C "$SRC" clean >/dev/null 2>&1 || true
make -C "$SRC" TOOLCHAIN="$LL_TOOLCHAIN" >"$LOG" 2>&1 || {
    echo "BUILD FAILED; tail of $LOG:"; tail -30 "$LOG"; exit 1;
}
tail -3 "$LOG"
[ -f "$SRC/$IMAGE" ] || { echo "BUILD FAILED: $SRC/$IMAGE missing" >&2; exit 1; }

SZ=$(stat -c %s "$SRC/$IMAGE")
SHA=$(sha256sum "$SRC/$IMAGE" | awk '{print $1}')
echo "image : $SRC/$IMAGE ($SZ bytes)"
echo "sha256: $SHA"

if [ "$PUBLISH" = "--publish" ]; then
    DEST="$LL_FIRMWARE/$PUB"
    mkdir -p "$DEST"
    cp "$SRC/$IMAGE" "$DEST/$IMAGE"
    echo "published: $DEST/$IMAGE"
    if [ "$IMAGE" != "loader.uImage" ] && [ -f "$SRC/loader.uImage" ]; then
        cp "$SRC/loader.uImage" "$DEST/loader.uImage"
        echo "published: $DEST/loader.uImage"
    fi
fi
