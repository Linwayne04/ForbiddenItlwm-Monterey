"""Check the two firmware images packaged by the Monterey target without a running kext."""
import hashlib
from pathlib import Path

firmware = Path(__file__).resolve().parents[1] / "itlwm" / "firmware"
expected = {
    "iwm-7265-17": "91f699308f102a9ed90217d813bfdb355464ece958a4f8ac96bba5e9d77fe870",
    "iwm-7265D-29": "f6776a50107cba4f68362b5cf8455f5a0db6a4e8d1e34f4ede6f26803458e25e",
}
for image, digest in expected.items():
    if hashlib.sha256((firmware / image).read_bytes()).hexdigest() != digest:
        raise SystemExit(f"Unexpected firmware SHA-256 for {image}")
    print(image, "SHA-256 OK")
