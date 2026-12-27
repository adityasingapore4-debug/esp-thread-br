#!/usr/bin/env bash

# Re-run a validation entrypoint with combined output in a private temporary log.
validation_capture() {
    local script_path="$1"
    shift
    local absolute_script log_path started elapsed exit_status pass_count fail_count skip_count warning_count state

    absolute_script="$(cd -- "$(dirname -- "$script_path")" && pwd)/$(basename -- "$script_path")" || return 125
    log_path="$(mktemp "${TMPDIR:-/tmp}/un-validation.XXXXXX.log")" || {
        printf 'FAIL %s: unable to create private validation log\n' "$(basename -- "$script_path")" >&2
        return 125
    }
    chmod 600 "$log_path" || {
        rm -f -- "$log_path"
        printf 'FAIL %s: unable to protect validation log\n' "$(basename -- "$script_path")" >&2
        return 125
    }

    started=$SECONDS
    UN_VALIDATION_CAPTURE_ACTIVE=1 bash "$absolute_script" "$@" >"$log_path" 2>&1
    exit_status=$?
    elapsed=$((SECONDS - started))

    pass_count="$(grep -Eic '(^|[^[:alpha:]])PASS([^[:alpha:]]|$)' "$log_path" || true)"
    fail_count="$(grep -Eic '(^|[^[:alpha:]])FAIL([^[:alpha:]]|$)|AddressSanitizer|UndefinedBehaviorSanitizer|ThreadSanitizer|runtime error:' "$log_path" || true)"
    skip_count="$(grep -Eic '(^|[^[:alpha:]])SKIP(PED)?([^[:alpha:]]|$)' "$log_path" || true)"
    warning_count="$(grep -Eic '(^|[^[:alpha:]])WARN(ING)?([^[:alpha:]]|$)' "$log_path" || true)"

    if (( exit_status != 0 || fail_count > 0 )); then
        state=FAIL
    elif (( warning_count > 0 )); then
        state=WARN
    elif (( pass_count == 0 && skip_count > 0 )); then
        state=SKIP
    else
        state=PASS
    fi
    printf '%s %s exit=%d pass=%d fail=%d skip=%d warning=%d elapsed=%ss log=%s\n' \
        "$state" "$(basename -- "$script_path")" "$exit_status" \
        "$pass_count" "$fail_count" "$skip_count" "$warning_count" "$elapsed" "$log_path"
    return "$exit_status"
}
