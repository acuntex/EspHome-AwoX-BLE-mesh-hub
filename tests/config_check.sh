#!/bin/sh
# Checks that settings which silently did nothing are rejected. Needs `esphome` on the path.
set -eu
cd "$(dirname "$0")"
variant=config-check.yaml
trap 'rm -f "$variant"' EXIT
failed=0

# $1: what the error message must say (not the option name alone, the printed config contains it too), $2: line added under awox_mesh
rejects() {
  sed "s/^awox_mesh:\$/awox_mesh:\n  $2/" test-dim.yaml >"$variant"
  if output=$(esphome config "$variant" 2>&1); then
    echo "accepted: $2"
    failed=1
  elif ! printf '%s' "$output" | grep -qF -- "$1"; then
    echo "other error for: $2"
    printf '%s\n' "$output" | tail -5
    failed=1
  fi
}

# $1: what the validated config must contain, $2: line added to the first device
accepts() {
  sed "s/^      type: WHITE_TEMP$/      type: WHITE_TEMP\n      $2/" test-dim.yaml >"$variant"
  if ! esphome config "$variant" 2>/dev/null | grep -qF -- "$1"; then
    echo "missing '$1' with: $2"
    failed=1
  fi
}

esphome config test-dim.yaml >/dev/null
accepts "schedules:" "diagnostics: true"
# a setting of the color loop on a light without colors
sed "s/^      type: WHITE_TEMP$/      type: WHITE_TEMP\n      set_fade_duration: {}/" test-dim.yaml >"$variant"
if ! esphome config "$variant" 2>&1 | grep -qF "needs a light of type RGB"; then
  echo "accepted a duration setting without colors"
  failed=1
fi
accepts "schedules:" 'diagnostics: "true"'
rejects "'command_retries' has been removed" "command_retries: 2"
rejects "'command_retry_delay' has been removed" "command_retry_delay: 3s"
rejects "'command_max_age' has been removed" "command_max_age: 20s"
rejects "'device_info' has been removed" "device_info: []"
rejects "value must be at most 60s" "command_window: 61s"
rejects "value must be at least 1s" "retry_delay: 500ms"
rejects "value must be at least 1s" "pairing_timeout: 0s"
rejects "is not listed in 'allowed_mesh_ids'" "allowed_mesh_ids: [99]"
[ "$failed" = 0 ] && echo "all config checks passed"
exit "$failed"
