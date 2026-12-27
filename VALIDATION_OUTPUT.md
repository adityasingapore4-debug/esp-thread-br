# Validation output

Source the repository's `validation_capture.sh` and pass an argument array after `--` to capture any local validation command without `eval`. The helper preserves the caller's working directory and inherited environment, stores combined output in a unique mode-0600 `${TMPDIR:-/tmp}` log, and prints one compact status line. Example direct invocations:

```bash
source tools/validation_capture.sh
validation_capture_command "idf.py build" -- idf.py -B /tmp/un-c6-build build
validation_capture_command "flutter test" -- flutter test --no-pub test/example_test.dart
```

`command_exit` is the wrapped command's status, or the signal status when interrupted. `validation_exit` is returned to the caller: original nonzero statuses are unchanged; zero becomes 1 for authoritative failure evidence or a log scan error. Failure to create, protect, or open the log, or to source the helper from a wrapper, returns 125 before the command starts. A warning preserves zero and reports `WARN`; recognized skip-only output reports `SKIP`. Marker counts are diagnostic counts, not test totals. Fatal evidence is limited to an anchored `[FAIL]` or line-start `FAIL` marker and named sanitizer/runtime fatal signatures, so expected negative-test prose and compiler flags do not fail a successful command.

A handled INT, TERM, or HUP is forwarded to the child and reported as failure with status 130, 143, or 129. A log that cannot be read produces `FAIL scan=FAIL reason=log_scan_error`; no-match is distinct from a read error. The helper checks log creation, permissions, and writability before launch. It cannot reliably detect every child-side partial write or output loss if the child still exits zero; command exit status and detected scan errors remain the available evidence. Logs are retained until manually removed; inspect them locally and do not upload raw logs.
