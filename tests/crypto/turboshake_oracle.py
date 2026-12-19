# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The oracle of crypto::turboshake128/256 and kt128/256
# (tests/crypto/sha3_derived.cpp): Keccak-p[1600, n_r] written again here,
# in Python and from FIPS 202 and RFC 9861 alone, its 24-round form held to
# hashlib's SHAKE128 and SHAKE256 before any answer is given. One case a
# line on the standard input, its answer a line on the standard output:
#
#   ts <128|256> <domain> <data hex or -> <length>     TurboSHAKE
#   kt <128|256> <custom hex or -> <data hex or -> <length>
#   ktp <128|256> <message length> <custom length> <length>
#       KT of ptn(message length) under ptn(custom length), RFC 9861's
#       pattern of bytes 0x00..0xFA repeated
import hashlib
import sys

MASK = (1 << 64) - 1


def rc_bit(t):
    r = 1
    for _ in range(t % 255):
        r <<= 1
        if r & 0x100:
            r ^= 0x171
    return r & 1


RC = []
for ir in range(24):
    c = 0
    for j in range(7):
        if rc_bit(j + 7 * ir):
            c |= 1 << ((1 << j) - 1)
    RC.append(c)

ROT = [[0] * 5 for _ in range(5)]
x, y = 1, 0
for t in range(24):
    ROT[x][y] = ((t + 1) * (t + 2) // 2) % 64
    x, y = y, (2 * x + 3 * y) % 5


def rotl(v, n):
    n %= 64
    return ((v << n) | (v >> (64 - n))) & MASK if n else v


def permute(lanes, rounds):
    a = [[lanes[x + 5 * y] for y in range(5)] for x in range(5)]
    for ir in range(24 - rounds, 24):
        c = [a[x][0] ^ a[x][1] ^ a[x][2] ^ a[x][3] ^ a[x][4] for x in range(5)]
        d = [c[(x - 1) % 5] ^ rotl(c[(x + 1) % 5], 1) for x in range(5)]
        a = [[a[x][y] ^ d[x] for y in range(5)] for x in range(5)]
        b = [[0] * 5 for _ in range(5)]
        for x in range(5):
            for y in range(5):
                b[y][(2 * x + 3 * y) % 5] = rotl(a[x][y], ROT[x][y])
        a = [[b[x][y] ^ (~b[(x + 1) % 5][y] & b[(x + 2) % 5][y]) for y in range(5)] for x in range(5)]
        a[0][0] ^= RC[ir]
    return [a[i % 5][i // 5] for i in range(25)]


def sponge(rate, rounds, data, domain, n):
    lanes = [0] * 25
    msg = bytearray(data) + bytes([domain])
    while len(msg) % rate:
        msg.append(0)
    msg[-1] ^= 0x80
    for off in range(0, len(msg), rate):
        for i in range(rate // 8):
            lanes[i] ^= int.from_bytes(msg[off + 8 * i:off + 8 * i + 8], 'little')
        lanes = permute(lanes, rounds)
    out = bytearray()
    while True:
        for i in range(rate // 8):
            out += lanes[i].to_bytes(8, 'little')
        if len(out) >= n:
            return bytes(out[:n])
        lanes = permute(lanes, rounds)


def turboshake(bits, data, domain, n):
    return sponge(168 if bits == 128 else 136, 12, data, domain, n)


def length_encode(x):
    b = x.to_bytes((x.bit_length() + 7) // 8, 'big') if x else b''
    return b + bytes([len(b)])


def kt(bits, m, c, n):
    s = m + c + length_encode(len(c))
    cv = 32 if bits == 128 else 64
    if len(s) <= 8192:
        return turboshake(bits, s, 0x07, n)
    node = s[:8192] + b'\x03' + b'\x00' * 7
    chunks = [s[i:i + 8192] for i in range(8192, len(s), 8192)]
    for ch in chunks:
        node += turboshake(bits, ch, 0x0B, cv)
    node += length_encode(len(chunks)) + b'\xff\xff'
    return turboshake(bits, node, 0x06, n)


def ptn(n):
    return bytes(i % 251 for i in range(n))


def unhex(s):
    return b'' if s == '-' else bytes.fromhex(s)


# the permutation written here is FIPS 202's: its 24 rounds give hashlib's SHAKE
for data in (b'', b'abc', bytes(range(200)) * 3):
    assert sponge(168, 24, data, 0x1F, 300) == hashlib.shake_128(data).digest(300)
    assert sponge(136, 24, data, 0x1F, 300) == hashlib.shake_256(data).digest(300)

for line in sys.stdin:
    f = line.split()
    if not f:
        continue
    if f[0] == 'ts':
        out = turboshake(int(f[1]), unhex(f[3]), int(f[2], 0), int(f[4]))
    elif f[0] == 'kt':
        out = kt(int(f[1]), unhex(f[3]), unhex(f[2]), int(f[4]))
    else:
        out = kt(int(f[1]), ptn(int(f[2])), ptn(int(f[3])), int(f[4]))
    print(out.hex(), flush=True)
