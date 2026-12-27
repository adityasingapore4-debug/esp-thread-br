#!/usr/bin/env bash
if [[ "${UN_VALIDATION_CAPTURE_ACTIVE:-0}" != 1 ]]; then
    # The wrapper captures verbose tool output without changing the test command's status.
    if ! source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/../../../../../tools/validation_capture.sh" 2>/dev/null; then
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=helper_source\n' "${0##*/}" >&2
        exit 125
    fi
    validation_capture "$0" "$@"
    exit $?
fi
set -euo pipefail
: "${UN_FIRMWARE_ROOT:?Set UN_FIRMWARE_ROOT to accepted Universal Node firmware directory}"
foundation="$(cd "$(dirname "$0")/.." && pwd)"
root="$(cd "$UN_FIRMWARE_ROOT" && pwd)"
out="$(mktemp -d /tmp/adr091-owner-handoff.XXXXXX)"
flags=(-std=gnu11 -Wall -Wextra -Werror -g -O0 -I"$foundation")
for dir in tests/stubs tests tests/support components/utils/include components/node_identity/include \
    components/ble_bridge/include components/device_core/include components/auth_domains/include \
    components/response_profile/include components/control_frame/include components/operation_context/include \
    components/resource_query/include components/rts/include components/unrr/include components/unrs/include \
    components/command_router/include components/command_coalescer/include components/authorization/include \
    components/mesh_auth/include components/transport/include components/reverse_route_registry/include \
    components/addressing/include components/physical_presence/include components/provisioning_v2/include \
    components/security_root/include components/security_root/private_include components/system_state/include \
    components/response_transfer/include; do
    flags+=(-I"$root/$dir")
done
case "${SANITIZER:-none}" in
    none) ;;
    address) flags+=(-fsanitize=address -fno-omit-frame-pointer -fno-pie -no-pie); export ASAN_OPTIONS=detect_leaks=0 ;;
    undefined) flags+=(-fsanitize=undefined -fno-omit-frame-pointer); export UBSAN_OPTIONS=halt_on_error=1 ;;
    thread) flags+=(-fsanitize=thread -fno-omit-frame-pointer -pthread) ;;
    *) echo "Unsupported sanitizer" >&2; exit 1 ;;
esac
extra=()
if [[ "${QUALIFICATION:-0}" == 1 ]]; then
    flags+=(-DUN_ADR091_COMMAND_QUALIFICATION)
    extra+=("$root/components/operation_context/operation_context.c")
fi
"${CC:-cc}" "${flags[@]}" "${extra[@]}" "$foundation/wifi_owner_handoff.c" "$foundation/wifi_codec.c" \
    "$foundation/wifi_transaction.c" "$foundation/wifi_store.c" "$foundation/wifi_recovery.c" \
    "$foundation/test/test_owner_handoff.c" -o "$out/test_owner_handoff"
"$out/test_owner_handoff"

if [[ "${QUALIFICATION:-0}" == 1 ]]; then
    "${CC:-cc}" "${flags[@]}" -ffunction-sections -fdata-sections -Wl,--gc-sections \
        "${extra[@]}" "$foundation/wifi_codec.c" "$foundation/wifi_transaction.c" \
        "$foundation/test/test_unsupported_ore.c" -o "$out/test_unsupported_ore"
    "$out/test_unsupported_ore"
fi
