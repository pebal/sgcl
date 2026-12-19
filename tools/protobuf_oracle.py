# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The oracle for the protobuf of sgcl/encoding (protobuf.h): protoc encodes
# random messages of tests/encoding/protobuf/test.proto and test2.proto
# written in its text format, and this script writes, beside each message's
# bytes, the JSON proto3's mapping gives of the same values (the mapping of
# the protobuf documentation, written out here), into a C++ header:
#
#     python3 tools/protobuf_oracle.py [--protoc /opt/homebrew/bin/protoc] > tests/encoding/protobuf_tests.h
#
# The maps' entries are given in the order of their keys' texts, the order
# encode writes a hash map in, so that the bytes are protoc's byte for byte.
import argparse
import base64
import json
import os
import random
import struct
import subprocess

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "encoding", "protobuf")


def quote(b):
    out = '"'
    for c in b:
        if c in (0x22, 0x5C):
            out += "\\" + chr(c)
        elif 0x20 <= c < 0x7F and c != 0x3F:
            out += chr(c)
        else:
            out += '\\x%02x""' % c
    return out + '"'


def text_string(s):
    return '"' + "".join("\\%03o" % b if b < 0x20 or b >= 0x7F or b in (0x22, 0x5C) else chr(b) for b in s.encode()) + '"'


def text_bytes(b):
    return '"' + "".join("\\%03o" % c for c in b) + '"'


STRINGS = ["", "a", "żółw", "tab\t", "quote\"", "\U0001F600", "x" * 70]
FLOATS = [0.5, -2.25, 1024.0, 3.0e10, -0.125]


def inner(r):
    a = r.choice([0, 1, -1, 300, 2**31 - 1, -2**31])
    s = r.choice(STRINGS)
    text = []
    js = {}
    if a:
        text.append("a: %d" % a)
        js["a"] = a
    if s:
        text.append("s: %s" % text_string(s))
        js["s"] = s
    return "{ " + " ".join(text) + " }", js


def all_message(r):
    text, js = [], {}

    def scalar(name, json_name, value, text_value=None, json_value=None, default=0):
        if value == default:
            return
        text.append("%s: %s" % (name, text_value if text_value is not None else value))
        js[json_name] = json_value if json_value is not None else value

    if r.randrange(2):
        scalar("i32", "i32", r.choice([1, -1, 127, 128, 2**31 - 1, -2**31]))
    if r.randrange(2):
        v = r.choice([1, -1, 2**53 + 1, 2**63 - 1, -2**63])
        scalar("i64", "i64", v, json_value=str(v))
    if r.randrange(2):
        scalar("u32", "u32", r.choice([1, 255, 2**32 - 1]))
    if r.randrange(2):
        v = r.choice([1, 2**64 - 1, 2**40])
        scalar("u64", "u64", v, json_value=str(v))
    if r.randrange(2):
        scalar("s32", "s32", r.choice([-1, 1, -2**31, 2**31 - 1]))
    if r.randrange(2):
        v = r.choice([-1, 1, -2**63, 2**63 - 1])
        scalar("s64", "s64", v, json_value=str(v))
    if r.randrange(2):
        scalar("f32", "f32", r.choice([1, 2**32 - 1]))
    if r.randrange(2):
        v = r.choice([1, 2**64 - 1])
        scalar("f64", "f64", v, json_value=str(v))
    if r.randrange(2):
        scalar("sf32", "sf32", r.choice([-1, 2**31 - 1]))
    if r.randrange(2):
        v = r.choice([-1, -2**63])
        scalar("sf64", "sf64", v, json_value=str(v))
    if r.randrange(2):
        scalar("fl", "fl", r.choice(FLOATS), default=0.0)
    if r.randrange(2):
        scalar("db", "db", r.choice(FLOATS + [0.1, 1e300]), text_value=None, default=0.0)
    if r.randrange(2):
        text.append("b: true")
        js["b"] = True
    if r.randrange(2):
        s = r.choice(STRINGS[1:])
        text.append("str: %s" % text_string(s))
        js["str"] = s
    if r.randrange(2):
        b = bytes(r.randrange(256) for _ in range(r.randrange(1, 20)))
        text.append("by: %s" % text_bytes(b))
        js["by"] = base64.b64encode(b).decode()
    if r.randrange(2):
        c = r.choice(["RED", "GREEN"])
        text.append("color: %s" % c)
        js["color"] = c
    if r.randrange(2):
        t, j = inner(r)
        text.append("inner %s" % t)
        js["inner"] = j
    if r.randrange(2):
        v = [r.choice([0, 1, -1, 300]) for _ in range(r.randrange(1, 5))]
        text += ["ri32: %d" % x for x in v]
        js["ri32"] = v
    if r.randrange(2):
        v = [r.choice(STRINGS) for _ in range(r.randrange(1, 4))]
        text += ["rstr: %s" % text_string(x) for x in v]
        js["rstr"] = v
    if r.randrange(2):
        items = [inner(r) for _ in range(r.randrange(1, 3))]
        text += ["rinner %s" % t for t, _ in items]
        js["rinner"] = [j for _, j in items]
    if r.randrange(2):
        v = [r.choice([0, -1, 1, -2**63]) for _ in range(r.randrange(1, 4))]
        text += ["rs64: %d" % x for x in v]
        js["rs64"] = [str(x) for x in v]
    if r.randrange(2):
        v = [r.choice(FLOATS) for _ in range(r.randrange(1, 4))]
        text += ["rdb: %r" % x for x in v]
        js["rdb"] = v
    if r.randrange(2):
        keys = sorted({r.choice(["a", "b", "żółw", "k1", "k10", "k2"]) for _ in range(r.randrange(1, 4))})
        vals = {k: r.choice([0, 1, -5]) for k in keys}
        text += ["m { key: %s value: %d }" % (text_string(k), vals[k]) for k in keys]
        js["m"] = vals
    if r.randrange(2):
        keys = sorted({r.choice([0, 1, -1, 9, 10, 2**40]) for _ in range(r.randrange(1, 4))}, key=str)
        entries = {k: inner(r) for k in keys}
        text += ["mi { key: %d value %s }" % (k, entries[k][0]) for k in keys]
        js["mi"] = {str(k): entries[k][1] for k in keys}
    choice = r.randrange(4)
    if choice == 1:
        s = r.choice(STRINGS)
        text.append("name: %s" % text_string(s))
        js["name"] = s
    elif choice == 2:
        n = r.choice([0, 7])
        text.append("number: %d" % n)
        js["number"] = n
    elif choice == 3:
        t, j = inner(r)
        text.append("sub %s" % t)
        js["sub"] = j
    if r.randrange(2):
        n = r.choice([0, 5])
        text.append("opt: %d" % n)
        js["opt"] = n
    if r.randrange(2):
        v = [r.choice(["COLOR_UNSPECIFIED", "RED", "GREEN"]) for _ in range(r.randrange(1, 4))]
        text += ["rcolor: %s" % x for x in v]
        js["rcolor"] = v
    if r.randrange(4) == 0:
        text.append("big_number_field: 42")
        js["bigNumberField"] = 42
    return "\n".join(text), js


def tree(r, depth):
    label = r.choice(["root", "a", "b", ""])
    kids = [tree(r, depth + 1) for _ in range(r.randrange(0, 3 if depth < 3 else 1))]
    text = []
    js = {}
    if label:
        text.append("label: %s" % text_string(label))
        js["label"] = label
    for t, j in kids:
        text.append("kids { %s }" % t)
    if kids:
        js["kids"] = [j for _, j in kids]
    return " ".join(text), js


def encode(protoc, proto, message, text):
    r = subprocess.run([protoc, "--encode=" + message, "-I" + HERE, os.path.join(HERE, proto)], input=text.encode(), capture_output=True)
    if r.returncode:
        raise SystemExit("protoc: %s\n%s" % (r.stderr.decode(), text))
    return r.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--protoc", default="/opt/homebrew/bin/protoc")
    a = ap.parse_args()
    r = random.Random(1999)
    print("//------------------------------------------------------------------------------")
    print("// SGCL: a C++20 application platform")
    print("// Copyright (c) 2022-2026 Sebastian Nibisz")
    print("// SPDX-License-Identifier: Apache-2.0")
    print("//------------------------------------------------------------------------------")
    print("// Generated by tools/protobuf_oracle.py (protoc's encoding of test.proto): do not edit.")
    print("#pragma once\n#include <string_view>\nnamespace protobuf_oracle {")
    print("struct pb_case { std::string_view message; std::string_view wire; std::string_view json; };")
    print("inline constexpr pb_case cases[] = {")
    for _ in range(600):
        text, js = all_message(r)
        b = encode(a.protoc, "test.proto", "sgcl_test.All", text)
        print("    {\"All\", std::string_view(%s, %d), %s}," % (quote(b), len(b), quote(json.dumps(js, ensure_ascii=False).encode())))
    for _ in range(100):
        text, js = tree(r, 0)
        b = encode(a.protoc, "test.proto", "sgcl_test.Tree", text)
        print("    {\"Tree\", std::string_view(%s, %d), %s}," % (quote(b), len(b), quote(json.dumps(js, ensure_ascii=False).encode())))
    for i in range(50):
        nums = [r.choice([1, -1, 300]) for _ in range(r.randrange(0, 4))]
        packed = [r.choice([1, -1, 300]) for _ in range(r.randrange(0, 4))]
        text = "id: %d\n" % i + "".join("nums: %d\n" % x for x in nums) + "".join("packed_nums: %d\n" % x for x in packed)
        js = {"id": i}
        if i % 3 == 0:
            text += "name: \"n%d\"\n" % i
            js["name"] = "n%d" % i
        if i % 4 == 0:
            text += "delta: %d\n" % (-i)
            js["delta"] = -i
        if nums:
            js["nums"] = nums
        if packed:
            js["packedNums"] = packed
        b = encode(a.protoc, "test2.proto", "sgcl_test2.Old", text)
        print("    {\"Old\", std::string_view(%s, %d), %s}," % (quote(b), len(b), quote(json.dumps(js).encode())))
    print("};\n}")


main()
