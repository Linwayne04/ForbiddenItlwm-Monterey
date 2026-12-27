#!/usr/bin/env python3
"""Summarize TCP progress on awdl0 without printing or storing addresses."""
import ipaddress
import re
import struct
import subprocess
import sys

seconds = int(sys.argv[1]) if len(sys.argv) > 1 else 30
interface = subprocess.check_output(["ifconfig", "awdl0"], text=True)
local = {
    ipaddress.IPv6Address(address).packed
    for address in re.findall(r"inet6 ([^% ]+)(?:%\w+)? ", interface)
}
capture = subprocess.Popen(
    ["/usr/sbin/tcpdump", "-i", "awdl0", "-n", "-s", "96", "-U", "-w", "-", "tcp port 8770"],
    stdout=subprocess.PIPE, stderr=subprocess.PIPE,
)
try:
    raw, status = capture.communicate(timeout=seconds)
except subprocess.TimeoutExpired:
    capture.terminate()
    raw, status = capture.communicate()
print(status.decode(errors="replace").strip())
if len(raw) < 24:
    sys.exit("No capture header")

endian = "<" if raw[:4] in (bytes.fromhex("d4c3b2a1"), bytes.fromhex("4d3cb2a1")) else ">"
flows = {}
position = 24
while position + 16 <= len(raw):
    captured = struct.unpack_from(endian + "I", raw, position + 8)[0]
    packet = raw[position + 16:position + 16 + captured]
    position += 16 + captured
    if len(packet) < 74 or packet[12:14] != b"\x86\xdd" or packet[20] != 6:
        continue
    source, destination = packet[22:38], packet[38:54]
    sport, dport, sequence, ack = struct.unpack_from("!HHII", packet, 54)
    header_bytes = (packet[66] >> 4) * 4
    data_bytes = max(0, struct.unpack_from("!H", packet, 18)[0] - header_bytes)
    flags = packet[67]
    if source in local:
        key, direction = (sport, destination, dport), 0
    elif destination in local:
        key, direction = (dport, source, sport), 1
    else:
        continue
    flow = flows.setdefault(key, {"start": [0, 0], "reply": [0, 0], "reset": [0, 0],
                                  "data": [[], []], "acks": [[], []]})
    if flags & 2:
        flow["reply" if flags & 16 else "start"][direction] += 1
    if flags & 4:
        flow["reset"][direction] += 1
    if flags & 16:
        flow["acks"][direction].append(ack)
    if data_bytes:
        flow["data"][direction].append((sequence, data_bytes))

for number, (key, flow) in enumerate(flows.items(), 1):
    verified_segments = []
    for direction in (0, 1):
        acked = 0
        for start, length in set(flow["data"][direction]):
            end = (start + length) & 0xffffffff
            if any((ack - end) & 0xffffffff < 0x80000000 for ack in flow["acks"][1-direction]):
                acked += 1
        verified_segments.append(acked)
    role = "Mac server" if key[0] == 8770 else "Mac client"
    print(f"flow {number} {role}: SYN {flow['start']}, SYN-ACK {flow['reply']}, "
          f"RST {flow['reset']}, data packets {[len(x) for x in flow['data']]}, "
          f"unique data segments covered by peer TCP ACK {verified_segments} (out/in)")
