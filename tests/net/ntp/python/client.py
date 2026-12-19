# An SNTP client written with Python's standard library alone (socket,
# struct, time): RFC 4330's request by hand to the port given, the answer's
# fields printed one per line ("name value"), so that the module's server
# is checked against an implementation of its own. Exits 1 without an
# answer in 30 seconds (a net, not a measure).
import socket
import struct
import sys
import time

port = int(sys.argv[1])
version = int(sys.argv[2]) if len(sys.argv) > 2 else 4
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(30)


def ntp(t):
    t += 2208988800
    return (int(t) << 32) | int((t - int(t)) * (1 << 32))


def unix(ts):
    return (ts >> 32) - 2208988800 + (ts & 0xFFFFFFFF) / (1 << 32)


t1 = time.time()
transmit = ntp(t1)
request = struct.pack("!BBbbII4sQQQQ", (0 << 6) | (version << 3) | 3, 0, 7, 0, 0, 0, b"\0\0\0\0", 0, 0, 0, transmit)
s.sendto(request, ("127.0.0.1", port))
try:
    data, _ = s.recvfrom(1024)
except socket.timeout:
    sys.exit(1)
t4 = time.time()
(lvm, stratum, poll, precision, root_delay, root_dispersion, ref, ref_time, originate, receive, xmit) = struct.unpack("!BBbbII4sQQQQ", data[:48])
print("size", len(data))
print("leap", lvm >> 6)
print("version", (lvm >> 3) & 7)
print("mode", lvm & 7)
print("stratum", stratum)
print("poll", poll)
print("precision", precision)
print("root_delay", root_delay)
print("root_dispersion", root_dispersion)
print("reference", ref.hex())
print("originate_matches", 1 if originate == transmit else 0)
print("offset_ms", int(round(((unix(receive) - t1) + (unix(xmit) - t4)) / 2 * 1000)))
print("delay_ms", "%.3f" % (((t4 - t1) - (unix(xmit) - unix(receive))) * 1000))
print("reference_before_receive", 1 if ref_time <= receive else 0)
print("transmit_not_before_receive", 1 if xmit >= receive else 0)
