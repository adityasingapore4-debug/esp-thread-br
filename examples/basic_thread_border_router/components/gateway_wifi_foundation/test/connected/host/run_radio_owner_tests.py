#!/usr/bin/env python3
"""Compile the actual owner radio functions against bounded host stubs."""
import pathlib
import subprocess
import tempfile
root = pathlib.Path(__file__).resolve().parent
harness = (root / 'test_radio_owner_harness.c').read_text()
runtime = (root.parent / 'wifi_ble_runtime.c').read_text()
start = runtime.index('static real_station_token_t station_token(')
end = runtime.index('\n#endif\nstatic void real_scan_poll', start)
source = harness.replace('/* IMPLEMENTATION */', runtime[start:end])
with tempfile.TemporaryDirectory(prefix='adr091-radio-owner-') as directory:
    source_path = pathlib.Path(directory) / 'test.c'
    binary_path = pathlib.Path(directory) / 'test'
    source_path.write_text(source)
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(source_path), '-o', str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)
