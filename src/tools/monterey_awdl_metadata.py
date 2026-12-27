"""Count local AirDrop packet types and directions without saving addresses or payloads."""
from collections import Counter
import re
import subprocess
import sys

seconds = int(sys.argv[1]) if len(sys.argv) > 1 else 45
local = re.search(r"inet6 (fe80::[^% ]+)", subprocess.check_output(["ifconfig", "awdl0"], text=True))[1]
capture = subprocess.Popen(
    ["/usr/sbin/tcpdump", "-i", "awdl0", "-n", "-l", "-s", "96", "port 8770 or udp port 5353"],
    stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
)
try:
    lines, status = capture.communicate(timeout=seconds)
except subprocess.TimeoutExpired:
    capture.terminate()
    lines, status = capture.communicate()
counts = Counter()
for line in lines.splitlines():
    endpoints = re.search(r"IP6 (\S+) > (\S+):", line)
    flags = re.search(r"Flags \[([^\]]+)\]", line)
    if endpoints:
        direction = "out" if endpoints[1].startswith(local + ".") else "in"
        kind = ("TCP " + flags[1] if flags else "UDP 8770") if ".8770" in line else "mDNS"
        counts[direction, kind] += 1
for key, count in sorted(counts.items()):
    print(*key, count)
print(status.strip())
