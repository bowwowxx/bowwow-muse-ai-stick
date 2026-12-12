#!/bin/sh
# M5Stack StickS3 wearable assistant: the sticks3 profile plus
# devices/sdkconfig.muse-m5stack-sticks3-assistant.
#
#   tools/muse/sticks3_assistant.sh build
#   tools/muse/sticks3_assistant.sh flash PORT
#   tools/muse/sticks3_assistant.sh monitor PORT
#   tools/muse/sticks3_assistant.sh clips PORT   # export + convert My Muse clips, then rebuild with them
#   tools/muse/sticks3_assistant.sh size         # app, partition and memory report
#
# The SDK token goes in build-muse-sticks3-assistant/sdkconfig
# (CONFIG_GADGET_SDK_TOKEN), never in this repo.
set -eu
cd "$(dirname "$0")/../.."
B=build-muse-sticks3-assistant
CLIPS=${MUSE_CLIPS_DIR:-$HOME/.local/share/muse-gadgets/sticks3-clips}
DEFAULTS="sdkconfig.defaults;devices/sdkconfig.muse;devices/sdkconfig.muse-m5stack-sticks3;devices/sdkconfig.muse-m5stack-sticks3-assistant"

if ! command -v idf.py >/dev/null 2>&1; then
    for e in "${IDF_EXPORT:-}" "${IDF_PATH:+$IDF_PATH/export.sh}" "$HOME/.espressif/esp-idf-v6.0.3/export.sh" "$HOME/esp/esp-idf-v6.0.3/export.sh"; do
        [ -n "$e" ] && [ -f "$e" ] && { . "$e" >/dev/null; break; }
    done
fi
idf() { idf.py -B "$B" -DIDF_TARGET=esp32s3 -DSDKCONFIG="$B/sdkconfig" -DSDKCONFIG_DEFAULTS="$DEFAULTS" "$@"; }

case "${1:?build|flash|monitor|clips|size}" in
build) idf reconfigure >/dev/null && idf build ;;
flash) idf -p "${2:?PORT}" flash ;;
monitor) idf -p "${2:?PORT}" monitor ;;
size) idf size && idf size-components | head -40 && idf partition-table ;;
clips)
    port=${2:?PORT}
    mkdir -p "$CLIPS" && chmod 700 "$CLIPS"
    python tools/muse/avatar_clips.py export --port "$port" --directory "$CLIPS" --clips idle waking working
    # The StickS3 has no files partition: the pack is built into the app.
    python tools/muse/avatar_clips.py convert --unbound --directory "$CLIPS" --output "$CLIPS/pack.mav" \
        --edge 160 --fps 15 --clips idle waking working
    sed -i '' '/^CONFIG_MUSE_AVATAR_ANIMATIONS_PACK=/d' "$B/sdkconfig"
    echo "CONFIG_MUSE_AVATAR_ANIMATIONS_PACK=\"$CLIPS/pack.mav\"" >> "$B/sdkconfig"
    idf build
    echo "Rebuilt with $CLIPS/pack.mav. Flash it: $0 flash $port" ;;
*) echo "unknown command: $1" >&2; exit 2 ;;
esac
