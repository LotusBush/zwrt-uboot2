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
[ -n "$MODEL" ] || { echo "usage: $0 <$(model_list | tr ' ' '|')> [--env] [--publish]" >&2; exit 2; }
shift || true
PUBLISH=""
ENVBOOT=0
for a in "$@"; do
    case "$a" in
        --publish) PUBLISH="--publish" ;;
        --env)     ENVBOOT=1 ;;
        *) echo "unknown option: $a" >&2; exit 2 ;;
    esac
done

SRC="$(model_get "$MODEL" srcdir)"
IMAGE="$(model_get "$MODEL" image)"
PUB="$(model_get "$MODEL" publish)"
MAKE_EXTRA=""
if [ "$ENVBOOT" = "1" ]; then
    ENV_IMG="$(model_get "$MODEL" env_image 2>/dev/null || true)"
    ENV_PUB="$(model_get "$MODEL" env_publish 2>/dev/null || true)"
    [ -n "$ENV_IMG" ] || { echo "$MODEL has no env-boot mode" >&2; exit 2; }
    IMAGE="$ENV_IMG"; PUB="$ENV_PUB"; MAKE_EXTRA="ENV_BOOT=1"
fi
LOG="${TMPDIR:-/tmp}/loader-build-$MODEL.log"

echo "=== [$MODEL] $(model_get "$MODEL" name) ==="
make -C "$SRC" clean >/dev/null 2>&1 || true
make -C "$SRC" TOOLCHAIN="$LL_TOOLCHAIN" $MAKE_EXTRA >"$LOG" 2>&1 || {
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
