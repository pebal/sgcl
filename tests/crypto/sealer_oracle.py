#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The oracle of crypto::sealer's formats (sgcl/crypto/sealer.h), written
apart from the library from the header's description and the RFCs: HKDF and
HMAC from Python's standard library (hashlib, hmac), ChaCha20, Poly1305 and
the AEAD of RFC 8439 §2.3-2.8 and HChaCha20 of draft-irtf-cfrg-xchacha-03
by hand. Arguments in hex (files by path), one command a run:

    seal          key purpose nonce24 data          -> sealed
    open          key purpose sealed                -> data | fail
    sign-token    key purpose expiry_ms payload     -> token
    verify-token  key purpose token                 -> <expiry_ms> <payload> | fail
    seal-token    key purpose nonce24 expiry_ms payload -> token
    open-token    key purpose token                 -> <expiry_ms> <payload> | fail
    seal-stream   key purpose dek nonce24 in out    -> (out written)
    open-stream   key purpose in out                -> ok | fail
    export-open   wrapping_key json_path            -> <id> <created> <key> per line | fail
    id            key                               -> the key's id (decimal)
"""
import base64
import hashlib
import hmac
import json
import struct
import sys

MASK = 0xffffffff


def rotl(v, c):
    return ((v << c) & MASK) | (v >> (32 - c))


def quarter(s, a, b, c, d):
    s[a] = (s[a] + s[b]) & MASK; s[d] = rotl(s[d] ^ s[a], 16)
    s[c] = (s[c] + s[d]) & MASK; s[b] = rotl(s[b] ^ s[c], 12)
    s[a] = (s[a] + s[b]) & MASK; s[d] = rotl(s[d] ^ s[a], 8)
    s[c] = (s[c] + s[d]) & MASK; s[b] = rotl(s[b] ^ s[c], 7)


def rounds(s):
    for _ in range(10):
        quarter(s, 0, 4, 8, 12); quarter(s, 1, 5, 9, 13); quarter(s, 2, 6, 10, 14); quarter(s, 3, 7, 11, 15)
        quarter(s, 0, 5, 10, 15); quarter(s, 1, 6, 11, 12); quarter(s, 2, 7, 8, 13); quarter(s, 3, 4, 9, 14)


CONST = [0x61707865, 0x3320646e, 0x79622d32, 0x6b206574]


def block(key, counter, nonce):
    init = CONST + list(struct.unpack('<8I', key)) + [counter] + list(struct.unpack('<3I', nonce))
    s = list(init)
    rounds(s)
    return struct.pack('<16I', *[(s[i] + init[i]) & MASK for i in range(16)])


def hchacha(key, n16):
    s = CONST + list(struct.unpack('<8I', key)) + list(struct.unpack('<4I', n16))
    rounds(s)
    return struct.pack('<8I', *(s[0:4] + s[12:16]))


def chacha(key, counter, nonce, data):
    out = bytearray()
    for i in range(0, len(data), 64):
        ks = block(key, counter + i // 64, nonce)
        out += bytes(a ^ b for a, b in zip(data[i:i + 64], ks))
    return bytes(out)


def poly1305(key, msg):
    r = int.from_bytes(key[:16], 'little') & 0x0ffffffc0ffffffc0ffffffc0fffffff
    s = int.from_bytes(key[16:], 'little')
    p = (1 << 130) - 5
    acc = 0
    for i in range(0, len(msg), 16):
        n = int.from_bytes(msg[i:i + 16] + b'\x01', 'little')
        acc = (acc + n) * r % p
    return ((acc + s) & ((1 << 128) - 1)).to_bytes(16, 'little')


def pad16(b):
    return b + bytes(-len(b) % 16)


def aead_seal(key, nonce, data, ad):
    otk = block(key, 0, nonce)[:32]
    ct = chacha(key, 1, nonce, data)
    mac = poly1305(otk, pad16(ad) + pad16(ct) + struct.pack('<QQ', len(ad), len(ct)))
    return ct + mac


def aead_open(key, nonce, sealed, ad):
    if len(sealed) < 16:
        return None
    ct, tag = sealed[:-16], sealed[-16:]
    otk = block(key, 0, nonce)[:32]
    mac = poly1305(otk, pad16(ad) + pad16(ct) + struct.pack('<QQ', len(ad), len(ct)))
    if not hmac.compare_digest(mac, tag):
        return None
    return chacha(key, 1, nonce, ct)


def x_seal(key, nonce24, data, ad):
    return aead_seal(hchacha(key, nonce24[:16]), b'\0\0\0\0' + nonce24[16:], data, ad)


def x_open(key, nonce24, sealed, ad):
    return aead_open(hchacha(key, nonce24[:16]), b'\0\0\0\0' + nonce24[16:], sealed, ad)


def hkdf(ikm, info, n=32, salt=b''):
    prk = hmac.new(salt or bytes(32), ikm, hashlib.sha256).digest()
    out, t, i = b'', b'', 1
    while len(out) < n:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t
        i += 1
    return out[:n]


def keys_of(key):
    return {
        'id': struct.unpack('>I', hmac.new(key, b'id', hashlib.sha256).digest()[:4])[0],
        'aead': hkdf(key, b'sgcl sealer v1 aead'),
        'mac': hkdf(key, b'sgcl sealer v1 mac'),
        'wrap': hkdf(key, b'sgcl sealer v1 wrap'),
    }


def b64(b):
    return base64.urlsafe_b64encode(b).rstrip(b'=').decode()


def unb64(t):
    return base64.urlsafe_b64decode(t + '=' * (-len(t) % 4))


def main(a):
    h = bytes.fromhex
    cmd = a[0]
    if cmd == 'id':
        print(keys_of(h(a[1]))['id'])
    elif cmd == 'seal':
        k, purpose, nonce, data = keys_of(h(a[1])), h(a[2]), h(a[3]), h(a[4])
        print((b'\x01' + struct.pack('>I', k['id']) + nonce + x_seal(k['aead'], nonce, data, b'sgcl-sealer-1' + purpose)).hex())
    elif cmd == 'open':
        k, purpose, s = keys_of(h(a[1])), h(a[2]), h(a[3])
        if len(s) < 45 or s[0] != 1 or struct.unpack('>I', s[1:5])[0] != k['id']:
            print('fail'); return
        r = x_open(k['aead'], s[5:29], s[29:], b'sgcl-sealer-1' + purpose)
        print('fail' if r is None else 'ok ' + r.hex())
    elif cmd == 'sign-token':
        k, purpose, expiry, payload = keys_of(h(a[1])), h(a[2]), int(a[3]), h(a[4])
        head = b'\x02' + struct.pack('>IQ', k['id'], expiry) + payload
        mac = hmac.new(k['mac'], head + struct.pack('>I', len(purpose)) + purpose, hashlib.sha256).digest()
        print(b64(head + mac))
    elif cmd == 'verify-token':
        k, purpose, t = keys_of(h(a[1])), h(a[2]), unb64(a[3])
        head, mac = t[:-32], t[-32:]
        want = hmac.new(k['mac'], head + struct.pack('>I', len(purpose)) + purpose, hashlib.sha256).digest()
        if t[0] != 2 or not hmac.compare_digest(want, mac):
            print('fail'); return
        print('ok %d %s' % (struct.unpack('>Q', head[5:13])[0], head[13:].hex()))
    elif cmd == 'seal-token':
        k, purpose, nonce, expiry, payload = keys_of(h(a[1])), h(a[2]), h(a[3]), int(a[4]), h(a[5])
        body = x_seal(k['aead'], nonce, struct.pack('>Q', expiry) + payload, b'sgcl-sealer-3' + purpose)
        print(b64(b'\x03' + struct.pack('>I', k['id']) + nonce + body))
    elif cmd == 'open-token':
        k, purpose, t = keys_of(h(a[1])), h(a[2]), unb64(a[3])
        if t[0] != 3:
            print('fail'); return
        r = x_open(k['aead'], t[5:29], t[29:], b'sgcl-sealer-3' + purpose)
        print('fail' if r is None else 'ok %d %s' % (struct.unpack('>Q', r[:8])[0], r[8:].hex()))
    elif cmd == 'seal-stream':
        k, purpose, dek, nonce = keys_of(h(a[1])), h(a[2]), h(a[3]), h(a[4])
        data = open(a[5], 'rb').read()
        head = b'\x04' + struct.pack('>I', k['id'])
        out = head + nonce + x_seal(k['wrap'], nonce, dek, head)
        chunks = [data[i:i + 65536] for i in range(0, len(data), 65536)] or [b'']
        for i, c in enumerate(chunks):
            n = bytes(3) + struct.pack('>Q', i) + (b'\x01' if i == len(chunks) - 1 else b'\x00')
            out += aead_seal(dek, n, c, b'sgcl-sealer-4' + purpose)
        open(a[6], 'wb').write(out)
    elif cmd == 'open-stream':
        k, purpose = keys_of(h(a[1])), h(a[2])
        s = open(a[3], 'rb').read()
        if len(s) < 77 or s[0] != 4:
            print('fail'); return
        dek = x_open(k['wrap'], s[5:29], s[29:77], s[:5])
        if dek is None:
            print('fail'); return
        body, out, i = s[77:], b'', 0
        while True:
            c = body[:65536 + 16]
            body = body[65536 + 16:]
            last = len(body) == 0
            n = bytes(3) + struct.pack('>Q', i) + (b'\x01' if last else b'\x00')
            r = aead_open(dek, n, c, b'sgcl-sealer-4' + purpose)
            if r is None:
                print('fail'); return
            out += r
            i += 1
            if last:
                break
        open(a[4], 'wb').write(out)
        print('ok')
    elif cmd == 'export-open':
        wk = hkdf(h(a[1]), b'sgcl sealer v1 export')
        doc = json.load(open(a[2]))
        for e in doc['keys']:
            s = unb64(e['sealed'])
            k = x_open(wk, s[:24], s[24:], struct.pack('>I', e['id']))
            if k is None or keys_of(k)['id'] != e['id']:
                print('fail'); return
            print('%d %d %s%s' % (e['id'], e['created'], k.hex(), ' primary' if e['id'] == doc['primary'] else ''))
    else:
        sys.exit('unknown command')


if __name__ == '__main__':
    main(sys.argv[1:])
