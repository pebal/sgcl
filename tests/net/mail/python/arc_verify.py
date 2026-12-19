#!/usr/bin/env python3
# An ARC verifier written apart from net::arc, from RFC 8617 §5.2 and RFC
# 6376's canonicalization, for the tests: Python's own parsing, OpenSSL's
# signature checks (the command line tool given first). Every ARC-Seal of
# the message is checked over the sets up to its own, and the newest
# ARC-Message-Signature over the message; the keys are given in a file of
# lines "<selector>._domainkey.<domain> <TAB> <record>". Prints "pass" or
# "fail <why>".
#
#   arc_verify.py OPENSSL MESSAGE.eml KEYS.txt
import base64
import hashlib
import os
import re
import subprocess
import sys
import tempfile


def fields_and_body(data):
    head, sep, body = data.partition(b"\r\n\r\n")
    lines = head.split(b"\r\n")
    fields = []
    for line in lines:
        if line[:1] in (b" ", b"\t") and fields:
            fields[-1] += b"\r\n" + line
        else:
            fields.append(line)
    return [f + b"\r\n" for f in fields], body


def name_of(field):
    return field.split(b":", 1)[0].strip().lower().decode()


def tags(value):
    out = {}
    for spec in value.split(";"):
        if not spec.strip():
            continue
        name, _, v = spec.partition("=")
        out[name.strip()] = re.sub(r"\s", "", v) if name.strip() in ("b", "bh") else v.strip()
    return out


def relaxed(field):
    name, _, value = field.partition(b":")
    value = value.replace(b"\r\n", b"")
    value = re.sub(rb"[ \t]+", b" ", value).strip(b" \t")
    return name.strip(b" \t").lower() + b":" + value + b"\r\n"


def canon_header(field, how):
    return field if how == "simple" else relaxed(field)


def canon_body(body, how):
    if how == "relaxed":
        lines = body.split(b"\r\n")
        lines = [re.sub(rb"[ \t]+", b" ", l).rstrip(b" ") for l in lines]
        body = b"\r\n".join(lines)
    while body.endswith(b"\r\n"):
        body = body[:-2]
    if body or how == "simple":
        body += b"\r\n"
    return body


def without_b(field):
    out = re.sub(rb"([;:]\s*b=)[^;]*", rb"\1", field, count=1)
    if not out.endswith(b"\r\n"):
        out += b"\r\n"
    return out


def openssl_verify(openssl, record, algorithm, data, signature):
    with tempfile.TemporaryDirectory() as d:
        key = base64.b64decode(record["p"])
        if algorithm == "ed25519-sha256":
            key = bytes.fromhex("302a300506032b6570032100") + key
        pem = "-----BEGIN PUBLIC KEY-----\n" + base64.encodebytes(key).decode() + "-----END PUBLIC KEY-----\n"
        open(os.path.join(d, "k.pem"), "w").write(pem)
        open(os.path.join(d, "s.bin"), "wb").write(signature)
        if algorithm == "rsa-sha256":
            open(os.path.join(d, "d.bin"), "wb").write(data)
            cmd = [openssl, "dgst", "-sha256", "-verify", "k.pem", "-signature", "s.bin", "d.bin"]
        else:
            open(os.path.join(d, "d.bin"), "wb").write(hashlib.sha256(data).digest())
            cmd = [openssl, "pkeyutl", "-verify", "-pubin", "-inkey", "k.pem", "-rawin", "-in", "d.bin", "-sigfile", "s.bin"]
        return subprocess.run(cmd, cwd=d, capture_output=True).returncode == 0


def instance_of(field, kind):
    value = field.split(b":", 1)[1].decode()
    if kind == "arc-authentication-results":
        first = value.split(";", 1)[0]
        return int(first.split("=", 1)[1].strip())
    return int(tags(value)["i"])


def main():
    openssl, message, keys_file = sys.argv[1:4]
    data = open(message, "rb").read()
    keys = {}
    for line in open(keys_file).read().splitlines():
        if line.strip():
            name, record = line.split("\t", 1)
            keys[name.strip().lower()] = tags(record)
    fields, body = fields_and_body(data)
    sets = {}
    for f in fields:
        n = name_of(f)
        if n in ("arc-seal", "arc-message-signature", "arc-authentication-results"):
            sets.setdefault(instance_of(f, n), {})[n] = f
    if not sets:
        print("fail no sets")
        return
    top = max(sets)
    if sorted(sets) != list(range(1, top + 1)) or any(len(s) != 3 for s in sets.values()):
        print("fail structure")
        return
    # every seal over the sets up to its own
    for i in range(1, top + 1):
        seal = sets[i]["arc-seal"]
        st = tags(seal.split(b":", 1)[1].decode())
        want_cv = "none" if i == 1 else "pass"
        if st["cv"] != want_cv:
            print("fail cv")
            return
        signed = b""
        for j in range(1, i + 1):
            signed += relaxed(sets[j]["arc-authentication-results"])
            signed += relaxed(sets[j]["arc-message-signature"])
            if j < i:
                signed += relaxed(sets[j]["arc-seal"])
        signed += relaxed(without_b(seal))[:-2]
        record = keys.get((st["s"] + "._domainkey." + st["d"]).lower())
        if not record or not openssl_verify(openssl, record, st["a"], signed, base64.b64decode(st["b"])):
            print("fail seal %d" % i)
            return
    # the newest message signature
    ams = sets[top]["arc-message-signature"]
    sig = tags(ams.split(b":", 1)[1].decode())
    head_how, _, body_how = sig.get("c", "simple/simple").partition("/")
    body_how = body_how or "simple"
    if base64.b64decode(sig["bh"]) != hashlib.sha256(canon_body(body, body_how)).digest():
        print("fail body hash")
        return
    used = {}
    signed = b""
    for name in [n.strip().lower() for n in sig["h"].split(":")]:
        candidates = [k for k, f in enumerate(fields) if name_of(f) == name]
        taken = used.get(name, len(fields))
        below = [k for k in candidates if k < taken]
        if below:
            signed += canon_header(fields[below[-1]], head_how)
            used[name] = below[-1]
        else:
            used[name] = -1
    signed += canon_header(without_b(ams), head_how)[:-2]
    record = keys.get((sig["s"] + "._domainkey." + sig["d"]).lower())
    if not record or not openssl_verify(openssl, record, sig["a"], signed, base64.b64decode(sig["b"])):
        print("fail message signature")
        return
    print("pass")


main()
