#!/usr/bin/env bash
set -euo pipefail
test_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
main_dir="${test_dir}/.."
binary="$(mktemp /tmp/gateway-reset-boot.XXXXXX)"
trap 'rm -f -- "$binary"' EXIT
gcc -std=c11 -Wall -Wextra -Werror -I"${test_dir}/stubs" -I"${main_dir}" \
    "${main_dir}/gateway_reset_boot.c" "${test_dir}/gateway_reset_boot_test.c" \
    -o "$binary"
"$binary"
