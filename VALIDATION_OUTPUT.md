# Validation output

Project-owned shell validation runners capture stdout and stderr in a unique mode-0600 file under `${TMPDIR:-/tmp}` and print one status line with exit status, recognized PASS/FAIL/SKIP/warning counts, elapsed seconds, and the log path. `WARN` means review the retained log; a nonzero command status remains unchanged. No log contents are printed automatically.

Logs remain available for diagnosis and are not uploaded. Remove a log after review with `rm -- /path/from/the/status/line`; do not attach raw logs to issues because they can contain local paths or credentials.
