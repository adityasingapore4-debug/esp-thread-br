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
f=components/gateway_wifi_foundation
runtime="$f/test/idf_runtime"
out=$(mktemp -d /tmp/adr091-runtime-host.XXXXXX)
flags=(-std=c11 -Wall -Wextra -Werror -pedantic -DADR091_SYNTHETIC_RUNTIME_SELFTEST=1 -I"$f" -I"$runtime/main" -I"$runtime/host/include")
case "${SANITIZER:-none}" in
 none) ;;
 address) flags+=(-fsanitize=address -fno-omit-frame-pointer -fno-pie -no-pie); export ASAN_OPTIONS=detect_leaks=0 ;;
 undefined) flags+=(-fsanitize=undefined -fno-omit-frame-pointer); export UBSAN_OPTIONS=halt_on_error=1 ;;
 *) exit 2 ;;
esac
cc "${flags[@]}" "$runtime/main/runtime_owner.c" "$runtime/host/test_runtime.c" "$f/wifi_codec.c" "$f/wifi_transaction.c" "$f/wifi_store.c" "$f/wifi_recovery.c" -o "$out/runtime_test"
"$out/runtime_test" | tee "$out/output"
! grep -q 'ADR091_RUNTIME_SELFTEST: FAIL' "$out/output"
grep -q 'ADR091_RUNTIME_SELFTEST: PASS owner_bytes=' "$out/output"
