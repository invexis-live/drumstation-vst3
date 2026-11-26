#!/usr/bin/env bash
# Run pluginval on the built VST3: $1 = pluginval binary, rest = extra launcher (e.g. xvfb-run -a).
# On failure the seed and the last lines become annotations, so they show without the raw log.
set -u
bin="$1"; shift
log=pluginval-$RANDOM.log
"$@" "$bin" --strictness-level 10 --timeout-ms 1200000 --validate build/DrumStationPlugin_artefacts/Release/VST3/DrumStation.vst3 > "$log" 2>&1
status=$?
tail -n 40 "$log"
if [ $status -ne 0 ]; then
  echo "::error title=pluginval exit $status::$(grep -m1 -i 'random seed' "$log")"
  tail -n 25 "$log" | sed 's/%/%25/g' | while IFS= read -r line; do echo "::error title=pluginval log::$line"; done
fi
exit $status
