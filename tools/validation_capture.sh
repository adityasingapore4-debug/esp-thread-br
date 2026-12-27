#!/usr/bin/env bash

# Counts are explicit output markers, not inferred test totals.
_validation_capture_count() {
    local pattern="$1" log_path="$2" output status
    if output="$(LC_ALL=C grep -Eic -- "$pattern" "$log_path" 2>/dev/null)"; then
        printf '%s\n' "$output"
        return 0
    else
        status=$?
        if (( status == 1 )); then
            printf '0\n'
            return 0
        fi
        return "$status"
    fi
}

_validation_capture_signal() {
    _validation_capture_caught_signal="$1"
    if [[ -n "${_validation_capture_child_pid:-}" ]]; then
        kill -s "$1" "$_validation_capture_child_pid" 2>/dev/null || true
    fi
}

_validation_capture_restore_trap() {
    local signal_name="$1" saved_trap="$2"
    if [[ -n "$saved_trap" ]]; then
        eval "$saved_trap"
    else
        trap - "$signal_name"
    fi
}

# Capture an argv array without evaluating or re-parsing it:
# validation_capture_command LABEL -- COMMAND ARG...
validation_capture_command() {
    local label safe_label safe_log log_path started elapsed
    local command_exit validation_exit pass_count fail_count skip_count warning_count
    local scan_error=0 state reason caught_signal signal_number child_status
    local saved_int saved_term saved_hup

    if (( $# < 3 )) || [[ "$2" != -- ]]; then
        printf 'FAIL validation_capture_command command_exit=not_started validation_exit=2 reason=usage\n' >&2
        return 2
    fi
    label="$1"
    shift 2
    if (( $# == 0 )); then
        printf 'FAIL validation_capture_command command_exit=not_started validation_exit=2 reason=empty_command\n' >&2
        return 2
    fi

    if ! log_path="$(mktemp "${TMPDIR:-/tmp}/un-validation.XXXXXX.log" 2>/dev/null)"; then
        printf -v safe_label '%q' "$label"
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=log_create elapsed=0s\n' "$safe_label" >&2
        return 125
    fi
    printf -v safe_label '%q' "$label"
    printf -v safe_log '%q' "$log_path"
    if ! chmod 600 -- "$log_path" 2>/dev/null; then
        rm -f -- "$log_path" 2>/dev/null || true
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=log_permissions elapsed=0s\n' "$safe_label" >&2
        return 125
    fi
    if ! { : >>"$log_path"; } 2>/dev/null; then
        rm -f -- "$log_path" 2>/dev/null || true
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=log_open elapsed=0s\n' "$safe_label" >&2
        return 125
    fi

    saved_int="$(trap -p INT)"
    saved_term="$(trap -p TERM)"
    saved_hup="$(trap -p HUP)"
    started=$SECONDS
    _validation_capture_caught_signal=""
    _validation_capture_child_pid=""
    trap '_validation_capture_signal INT' INT
    trap '_validation_capture_signal TERM' TERM
    trap '_validation_capture_signal HUP' HUP
    ( "$@" >>"$log_path" 2>&1 ) 2>/dev/null &
    _validation_capture_child_pid=$!
    if wait "$_validation_capture_child_pid"; then
        command_exit=0
    else
        command_exit=$?
    fi
    caught_signal="$_validation_capture_caught_signal"
    if [[ -n "$caught_signal" ]]; then
        case "$caught_signal" in
            INT) signal_number=2 ;;
            TERM) signal_number=15 ;;
            HUP) signal_number=1 ;;
        esac
        kill -s "$caught_signal" "$_validation_capture_child_pid" 2>/dev/null || true
        if wait "$_validation_capture_child_pid" 2>/dev/null; then
            child_status=0
        else
            child_status=$?
        fi
        command_exit=$((128 + signal_number))
    else
        child_status="$command_exit"
    fi
    trap - INT TERM HUP
    _validation_capture_restore_trap INT "$saved_int"
    _validation_capture_restore_trap TERM "$saved_term"
    _validation_capture_restore_trap HUP "$saved_hup"
    _validation_capture_child_pid=""
    elapsed=$((SECONDS - started))

    if pass_count="$(_validation_capture_count '(^|[^[:alpha:]])PASS([^[:alpha:]]|$)' "$log_path")"; then :; else scan_error=1; pass_count=0; fi
    if fail_count="$(_validation_capture_count '^[[:space:]]*(\[FAIL\]|FAIL([[:space:]:]|$))|ERROR: (AddressSanitizer|LeakSanitizer)|AddressSanitizer:DEADLYSIGNAL|runtime error:|ThreadSanitizer: data race|MemorySanitizer: use-of-uninitialized-value' "$log_path")"; then :; else scan_error=1; fail_count=0; fi
    if skip_count="$(_validation_capture_count '(^|[^[:alpha:]])SKIP(PED)?([^[:alpha:]]|$)' "$log_path")"; then :; else scan_error=1; skip_count=0; fi
    if warning_count="$(_validation_capture_count '(^|[^[:alpha:]])WARN(ING)?([^[:alpha:]]|$)|(^|[[:space:]])warning:' "$log_path")"; then :; else scan_error=1; warning_count=0; fi

    reason=""
    if (( scan_error != 0 )); then reason=log_scan_error; fi
    if [[ -n "$caught_signal" ]]; then
        reason="signal_$caught_signal"
        validation_exit=$command_exit
    elif (( command_exit != 0 )); then
        validation_exit=$command_exit
    elif (( scan_error != 0 )); then
        validation_exit=1
        reason=log_scan_error
    elif (( fail_count != 0 )); then
        validation_exit=1
        reason=fatal_evidence
    else
        validation_exit=0
    fi

    if (( validation_exit != 0 )); then
        state=FAIL
    elif (( warning_count != 0 )); then
        state=WARN
    elif (( pass_count == 0 && skip_count != 0 )); then
        state=SKIP
    else
        state=PASS
    fi
    local scan_state=OK
    (( scan_error == 0 )) || scan_state=FAIL
    printf '%s %s command_exit=%d validation_exit=%d scan=%s pass_markers=%s fail_markers=%s skip_markers=%s warning_markers=%s elapsed=%ss' \
        "$state" "$safe_label" "$command_exit" "$validation_exit" \
        "$scan_state" "$pass_count" "$fail_count" "$skip_count" "$warning_count" "$elapsed"
    [[ -z "$reason" ]] || printf ' reason=%s' "$reason"
    printf ' log=%s\n' "$safe_log"
    return "$validation_exit"
}

# Compatibility adapter for the repository-owned Bash wrappers.
validation_capture() {
    if (( $# == 0 )); then
        printf 'FAIL validation_capture command_exit=not_started validation_exit=2 reason=usage\n' >&2
        return 2
    fi
    local script_path="$1" absolute_script
    shift
    if ! absolute_script="$(cd -- "$(dirname -- "$script_path")" 2>/dev/null && pwd)/$(basename -- "$script_path")"; then
        printf 'FAIL %s command_exit=not_started validation_exit=125 reason=script_path\n' "${script_path##*/}" >&2
        return 125
    fi
    validation_capture_command "${script_path##*/}" -- env UN_VALIDATION_CAPTURE_ACTIVE=1 bash "$absolute_script" "$@"
}
