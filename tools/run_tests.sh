#!/bin/sh
# Run this repository's own tests, one process per group so they finish sooner.
cd "$(dirname "$0")/.." || exit 2
logs=$(mktemp -d) || exit 2
trap 'rm -rf "$logs"' EXIT
python3 -m pytest -q -p no:cacheprovider tests --ignore=tests/test_native.py >"$logs/1" 2>&1 & a=$!
python3 -m pytest -q -p no:cacheprovider tests/test_native.py -k "core or sanitizers" >"$logs/2" 2>&1 & b=$!
python3 -m pytest -q -p no:cacheprovider tests/test_native.py -k "not (core or sanitizers)" >"$logs/3" 2>&1 & c=$!
status=0
wait $a || status=1
wait $b || status=1
wait $c || status=1
cat "$logs/1" "$logs/2" "$logs/3"
exit $status
