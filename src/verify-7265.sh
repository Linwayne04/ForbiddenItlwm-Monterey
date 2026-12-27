#!/bin/sh
# Sanitized host tests. No kext loading, radio access or EFI writes.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/monterey_7265.py
for t in monterey_7265 monterey_election_repro monterey_link_stats monterey_native_mi \
         monterey_peer_pacing monterey_ba_peers monterey_tx_budget awdl_amsdu awdl_ba_tx_rules \
         awdl_data_frame awdl_data_payload awdl_rx_dup awdl_iwm_receive \
         awdl_iwm_transmit awdl_iwm_roc awdl_iwm_beacon; do
    xcrun clang++ -std=c++14 -mmacosx-version-min=12.0 -Iinclude \
        -fsanitize=address,undefined -fno-sanitize-recover=all "tests/$t.cpp" -o "$tmp/$t"
    if [ "$t" = monterey_7265 ]; then
        # The original API 17 compatibility policy is also kept in this tree.
        "$tmp/$t" 17.3216344376.0
    else
        "$tmp/$t"
    fi
done
python3 tests/monterey_amsdu.py
python3 tests/monterey_ba_firmware.py
python3 tests/monterey_latency.py
python3 tests/awdl_iwm_lifecycle.py
python3 tests/awdl_iwm_tx_lifecycle.py
python3 tests/attach7265.py
