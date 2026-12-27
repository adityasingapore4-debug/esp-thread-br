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
qualification_dir=$(cd "$(dirname "$0")/.." && pwd)
artifact_dir=$(mktemp -d /tmp/adr091-fixture-guard.XXXXXX)
cc -std=c11 -Wall -Wextra -Werror -pedantic \
    -I"$qualification_dir/main" \
    "$qualification_dir/main/fixture_guard.c" \
    "$qualification_dir/main/fixture_allowlist.c" \
    "$qualification_dir/main/result_protocol.c" \
    "$qualification_dir/main/qualification_main.c" \
    "$qualification_dir/host/test_fixture_guard.c" \
    -o "$artifact_dir/test_fixture_guard"
"$artifact_dir/test_fixture_guard"
echo "Artifacts: $artifact_dir"
