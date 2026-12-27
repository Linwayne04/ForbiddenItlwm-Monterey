#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/monterey_7265.py
for t in monterey_7265 awdl_iwm_receive awdl_iwm_transmit awdl_iwm_roc awdl_iwm_beacon; do
    xcrun clang++ -std=c++14 -mmacosx-version-min=12.0 -Iinclude -fsanitize=address,undefined -fno-sanitize-recover=all "tests/$t.cpp" -o "$tmp/$t"
    "$tmp/$t" 17.3216344376.0
done
python3 tests/awdl_iwm_lifecycle.py
python3 tests/awdl_iwm_tx_lifecycle.py
python3 tests/attach7265.py
