#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Recording keys include device handles; a fresh process prevents old devices' records aliasing.
set -euo pipefail
exe=$1
shift
list=$("$exe" --list)
count=0
for scope in "$@"; do
  mapfile -t cases < <(printf '%s\n' "$list" | sed -n "s/^\(tests::$scope::.*\): test$/\1/p")
  test "${#cases[@]}" -gt 0
  for case in "${cases[@]}"; do
    timeout 150 "$exe" "$case" --exact --test-threads=1 --nocapture
    count=$((count + 1))
  done
done
printf 'isolated adjacent tests passed: %s\n' "$count"
