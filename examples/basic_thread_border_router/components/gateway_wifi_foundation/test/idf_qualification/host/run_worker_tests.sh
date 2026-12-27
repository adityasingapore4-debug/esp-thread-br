#!/usr/bin/env bash
if [[ "${UN_VALIDATION_CAPTURE_ACTIVE:-0}" != 1 ]]; then
    # The wrapper captures verbose tool output without changing the test command's status.
    if ! source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/../../../../../../../tools/validation_capture.sh" 2>/dev/null; then
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=helper_source\n' "${0##*/}" >&2
        exit 125
    fi
    validation_capture "$0" "$@"
    exit $?
fi
set -euo pipefail
cd "$(dirname "$0")/../../../../.."
foundation=components/gateway_wifi_foundation
host="$foundation/test/idf_qualification/host"
out=$(mktemp -d /tmp/adr091-worker.XXXXXX)
flags=(-std=c11 -Wall -Wextra -Werror -pedantic -pthread -DWIFI_RECOVERY_HOST_TEST -I"$foundation" -I"$host")
if [[ ${SANITIZE:-0} == 1 ]]; then
  flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
  export ASAN_OPTIONS=detect_leaks=0
fi
cc "${flags[@]}" "$foundation/wifi_codec.c" "$foundation/wifi_transaction.c" \
  "$foundation/wifi_store.c" "$foundation/wifi_recovery.c" \
  "$host/worker_scheduler.c" "$host/test_worker_integration.c" -o "$out/test_worker"
"$out/test_worker"
echo "Artifacts: $out"
