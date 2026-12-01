#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d /tmp/station-fixture.XXXXXXXX)
flags=(-std=c11 -Wall -Wextra -Werror)
case "${SANITIZER:-none}" in
  none) ;;
  address) flags+=(-fsanitize=address -fno-omit-frame-pointer -fno-pie -no-pie); export ASAN_OPTIONS=detect_leaks=0 ;;
  undefined) flags+=(-fsanitize=undefined -fno-omit-frame-pointer); export UBSAN_OPTIONS=halt_on_error=1 ;;
  *) exit 2 ;;
esac
"${CC:-cc}" "${flags[@]}" -I"$here" "$here/test_station_fixture_policy.c" -o "$out/test"
"$out/test"
echo 'Station fixture policy tests passed'
