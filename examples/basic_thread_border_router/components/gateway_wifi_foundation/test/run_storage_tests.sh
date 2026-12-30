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
cd "$(dirname "$0")/../../.."
foundation=components/gateway_wifi_foundation
out_dir=$(mktemp -d /tmp/m4w2b-tests.XXXXXX)
echo "Artifacts: $out_dir"
flags=(-std=c11 -Wall -Wextra -Werror -pedantic -I"$foundation")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
    export ASAN_OPTIONS=detect_leaks=0
fi
for test_name in test_wifi test_closure test_review test_codec_qualification test_transaction_qualification fuzz_request test_storage test_recovery; do
    test_defines=()
    if [[ $test_name == test_recovery ]]; then test_defines+=(-DWIFI_RECOVERY_HOST_TEST); fi
    cc "${flags[@]}" "${test_defines[@]}" "$foundation/wifi_codec.c" "$foundation/wifi_transaction.c" \
        "$foundation/wifi_store.c" "$foundation/wifi_recovery.c" \
        "$foundation/test/$test_name.c" -pthread -o "$out_dir/$test_name"
    "$out_dir/$test_name"
done
for variant in locked synthetic real_dev; do
    defines=()
    if [[ $variant == synthetic ]]; then defines+=(-DWIFI_NVS_ISOLATED_SYNTHETIC_TEST); fi
    if [[ $variant == real_dev ]]; then defines+=(-DWIFI_NVS_REAL_DEVELOPMENT_PERSISTENCE -DUN_ADR091_PHYSICAL_BLE_QUALIFICATION); fi
    cc "${flags[@]}" "${defines[@]}" -I"$foundation/test/nvs_stub" \
        "$foundation/wifi_store_nvs.c" "$foundation/test/test_nvs_adapter.c" \
        -o "$out_dir/nvs_$variant"
    "$out_dir/nvs_$variant"
    if [[ $variant == locked ]]; then
        for reset_case in empty populated erase commit readback; do
            "$out_dir/nvs_$variant" "reset-$reset_case"
        done
        for legacy_case in empty populated erase commit readback; do
            "$out_dir/nvs_$variant" "legacy-$legacy_case"
        done
    fi
    if [[ $variant != locked ]]; then "$out_dir/nvs_$variant" commit; fi
done
cc "${flags[@]}" "$foundation/wifi_reset_driver.c" \
    "$foundation/test/test_reset_driver.c" -o "$out_dir/test_reset_driver"
"$out_dir/test_reset_driver"
python3 "$foundation/test/test_vectors.py"
