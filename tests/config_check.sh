#!/bin/sh
# Checks that settings which silently did nothing are rejected. Needs `esphome` on the path.
set -eu
cd "$(dirname "$0")"
variant=config-check.yaml
trap 'rm -f "$variant"' EXIT
failed=0

# $1: what the error must say, $2: line added under awox_mesh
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

esphome config test-dim.yaml >/dev/null
rejects "'command_retries' has been removed" "command_retries: 2"
rejects "'command_retry_delay' has been removed" "command_retry_delay: 3s"
rejects "'command_max_age' has been removed" "command_max_age: 20s"
rejects "'device_info' has been removed" "device_info: []"
rejects "command_window" "command_window: 61s"
rejects "retry_delay" "retry_delay: 500ms"
rejects "pairing_timeout" "pairing_timeout: 0s"
rejects "is not listed in 'allowed_mesh_ids'" "allowed_mesh_ids: [99]"
[ "$failed" = 0 ] && echo "all config checks passed"
exit "$failed"
