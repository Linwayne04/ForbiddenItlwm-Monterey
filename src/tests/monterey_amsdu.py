"""Exercise the Monterey AWDL dequeue and submit paths with host mbufs and a mock radio."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
airport = (root / 'ForbiddenItlwm/AirportItlwm.cpp').read_text()
iwm = (root / 'itlwm/hal_iwm/mac80211.cpp').read_text()


def method(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


driver = '\n'.join([
    method(airport, 'void AirportItlwm::\nrequestPacketTx('),
    method(airport, 'mbuf_t AirportItlwm::prepareAwdlData('),
    method(iwm, 'bool ItlIwm::montereyAwdlTryPair('),
    method(iwm, 'int ItlIwm::montereyAwdlTxSubmit('),
    method(iwm, 'unsigned ItlIwm::montereyAwdlTxFreeDataSlots('),
])

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'monterey_tx.inc').write_text(driver)
    subprocess.run([
        'xcrun', 'clang++', '-std=c++14', '-fsanitize=address,undefined',
        '-fno-sanitize-recover=all', '-I', str(path), '-I', str(root / 'include'),
        '-I', str(root / 'itlwm'), str(root / 'tests/monterey_amsdu_host.cpp'),
        '-o', str(path / 'test'),
    ], check=True)
    subprocess.run([path / 'test'], check=True)
