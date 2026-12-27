#!/usr/bin/env bash
if [[ "${UN_VALIDATION_CAPTURE_ACTIVE:-0}" != 1 ]]; then
    # The wrapper captures verbose tool output without changing the test command's status.
    if ! source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/../../../tools/validation_capture.sh" 2>/dev/null; then
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=helper_source\n' "${0##*/}" >&2
        exit 125
    fi
    validation_capture "$0" "$@"
    exit $?
fi
# HOST_UNIT ONLY: production callbacks with substituted ESP-IDF and TLS APIs.
set -euo pipefail
cd "$(dirname "$0")/.."
export P4_HTTPS_RUNTIME_MOCK=1
export P4_TEST_SOURCE=components/universal_node_gateway/test/gateway_p4_https_lifecycle_test.c
export P4_TEST_OUTPUT=/tmp/gateway-p4-https-lifecycle-test
bash scripts/run_p4_auth_host_tests.sh
