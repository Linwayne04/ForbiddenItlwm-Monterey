# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise production Monterey BA workers with a recording firmware stub."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
hal = root / "itlwm/hal_iwm"
iwm = (hal / "ItlIwm.cpp").read_text()
mac = (hal / "mac80211.cpp").read_text()


def method(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


methods = [method(iwm, name) for name in (
    "void ItlIwm::iwm_monterey_publish_ba(",
    "int ItlIwm::iwm_monterey_ba_sta_cmd(",
    "int ItlIwm::iwm_monterey_remove_rx_tid(",
    "void ItlIwm::iwm_monterey_tx_ba_teardown(",
    "int ItlIwm::iwm_monterey_ensure_peer_sta(",
    "static bool montereyBurstReady(",
    "void ItlIwm::iwm_monterey_tx_ba_task(",
    "void ItlIwm::iwm_monterey_rx_ba_task(",
)]
methods.append(method(mac, "void ItlIwm::iwm_monterey_fault("))
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / "monterey_ba.inc").write_text("\n".join(methods))
    subprocess.run([
        "xcrun", "clang++", "-std=c++14", "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all", "-I", str(path), "-I", str(root / "include"),
        "-I", str(root / "itlwm"), str(root / "tests/monterey_ba_firmware_host.cpp"),
        "-o", str(path / "test"),
    ], check=True)
    subprocess.run([path / "test"], check=True)
