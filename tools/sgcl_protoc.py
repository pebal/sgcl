#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# .proto files to a C++ header of structs with describe(field_list&), the
# types encoding::protobuf reads and writes (sgcl/encoding/protobuf.h):
#
#     python3 tools/sgcl_protoc.py [-I dir]... [--protoc path] [--namespace a::b] -o out.h a.proto [b.proto...]
#
# protoc itself reads the files (--descriptor_set_out, --include_imports): the
# grammar, the imports, the options and the JSON names are protoc's, never
# parsed again here. This script decodes the FileDescriptorSet with a reader of
# the wire format of its own (the standard library only) and writes, for every
# message of the files named (and of what they import), a struct:
#
#   - a field of a scalar type as its C++ type (int32 int32_t, sint32 int32_t
#     .zigzag(), fixed32 uint32_t .fixed(), sfixed64 int64_t .fixed(), bytes
#     vector<byte>, string string, an enum its enum class), proto3's implicit
#     presence as the plain type, explicit presence (proto2's optional, proto3's
#     optional) as optional<T>, proto2's required with .required() and a
#     default value as the member's initializer;
#   - a message field as optional<T>, or tracked_ptr<T> where the types refer
#     to one another in a cycle a value cannot hold; repeated as vector<T>, a
#     map as map<K, V>; proto2's repeated numbers unpacked unless packed=true,
#     proto3's packed unless packed=false;
#   - a oneof as optional<variant<...>> with .oneof(names, numbers);
#   - vector<byte> unknown_fields, kept by keep_unknown: what a reader does not
#     know is written back;
#   - an enum as enum class E : int32_t with its values, and .names() of the
#     values from 0 when they are few and contiguous enough for proto3's JSON;
#   - a service as a struct of the paths of its methods, "/pkg.Service/Method",
#     and their streaming; with --grpc, in it too a client of the service
#     over a net::grpc::channel (a method per RPC in snake_case: unary ones
#     as name and async_name, streaming ones as net::grpc::client_call),
#     handlers, a struct of a function per RPC that the program sets, and
#     add_to(server, handlers), which registers the ones set and the
#     descriptors of the files for the server's reflection.
#
# Nested types are flattened as protoc's C++ names them (Outer_Inner); the
# package is the namespace (--namespace replaces it; files of several
# packages, or of none, share the namespace proto). Groups and extensions of
# proto2, and editions, are refused: a group is deprecated, an extension needs
# a registry, editions are not read.
import argparse
import os
import subprocess
import sys
import tempfile

# --- a reader of the wire format, enough for descriptor.proto ---


def read_varint(b, i):
    v = 0
    shift = 0
    while True:
        c = b[i]
        i += 1
        v |= (c & 0x7F) << shift
        if not c & 0x80:
            return v, i
        shift += 7


def fields(b):
    """(number, wire, value) of a message's bytes; value: int or bytes"""
    i = 0
    out = []
    while i < len(b):
        tag, i = read_varint(b, i)
        n, w = tag >> 3, tag & 7
        if w == 0:
            v, i = read_varint(b, i)
        elif w == 1:
            v = int.from_bytes(b[i:i + 8], "little")
            i += 8
        elif w == 5:
            v = int.from_bytes(b[i:i + 4], "little")
            i += 4
        elif w == 2:
            ln, i = read_varint(b, i)
            v = b[i:i + ln]
            i += ln
        else:
            raise SystemExit("sgcl_protoc: a group in a descriptor")
        out.append((n, w, v))
    return out


def one(fs, n, default=None):
    for k, _, v in fs:
        if k == n:
            default = v
    return default


def many(fs, n):
    return [v for k, _, v in fs if k == n]


def text(v):
    return v.decode("utf-8") if isinstance(v, (bytes, bytearray)) else v


def signed32(v):
    v &= 0xFFFFFFFFFFFFFFFF
    return v - (1 << 64) if v >= 1 << 63 else v

# --- the model ---


TYPE_DOUBLE, TYPE_FLOAT, TYPE_INT64, TYPE_UINT64, TYPE_INT32, TYPE_FIXED64, TYPE_FIXED32, TYPE_BOOL, TYPE_STRING, TYPE_GROUP, \
    TYPE_MESSAGE, TYPE_BYTES, TYPE_UINT32, TYPE_ENUM, TYPE_SFIXED32, TYPE_SFIXED64, TYPE_SINT32, TYPE_SINT64 = range(1, 19)

SCALARS = {
    TYPE_DOUBLE: ("double", ""), TYPE_FLOAT: ("float", ""), TYPE_INT64: ("int64_t", ""), TYPE_UINT64: ("uint64_t", ""),
    TYPE_INT32: ("int32_t", ""), TYPE_FIXED64: ("uint64_t", ".fixed()"), TYPE_FIXED32: ("uint32_t", ".fixed()"),
    TYPE_BOOL: ("bool", ""), TYPE_STRING: ("string", ""), TYPE_BYTES: ("vector<byte>", ""), TYPE_UINT32: ("uint32_t", ""),
    TYPE_SFIXED32: ("int32_t", ".fixed()"), TYPE_SFIXED64: ("int64_t", ".fixed()"), TYPE_SINT32: ("int32_t", ".zigzag()"),
    TYPE_SINT64: ("int64_t", ".zigzag()"),
}
PACKABLE = {TYPE_DOUBLE, TYPE_FLOAT, TYPE_INT64, TYPE_UINT64, TYPE_INT32, TYPE_FIXED64, TYPE_FIXED32, TYPE_BOOL, TYPE_UINT32, TYPE_ENUM,
            TYPE_SFIXED32, TYPE_SFIXED64, TYPE_SINT32, TYPE_SINT64}

KEYWORDS = set("""alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t class compl concept
const consteval constexpr constinit const_cast continue co_await co_return co_yield decltype default delete do double dynamic_cast else enum
explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq
private protected public register reinterpret_cast requires return short signed sizeof static static_assert static_cast struct switch
template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq
string vector map optional variant byte describe unknown_fields""".split())


def ident(name):
    return name + "_" if name in KEYWORDS else name


class Message:
    def __init__(self, full, cname, proto, syntax, file):
        self.full = full          # .pkg.Outer.Inner
        self.cname = cname        # Outer_Inner
        self.proto = proto        # the DescriptorProto's fields
        self.syntax = syntax
        self.file = file
        self.map_entry = False


class Enum:
    def __init__(self, full, cname, values):
        self.full = full
        self.cname = cname
        self.values = values      # [(name, number)]


def collect(fds):
    messages, enums, services, files = {}, {}, [], []
    for fb in many(fields(fds), 1):
        f = fields(fb)
        name = text(one(f, 1, b""))
        package = text(one(f, 2, b""))
        syntax = text(one(f, 12, b"")) or "proto2"
        if syntax not in ("proto2", "proto3"):
            raise SystemExit("sgcl_protoc: %s: syntax %s is not read (editions)" % (name, syntax))
        files.append((name, package))
        prefix = "." + package if package else ""

        def walk_enum(eb, scope, cscope):
            e = fields(eb)
            ename = text(one(e, 1))
            values = []
            for vb in many(e, 2):
                v = fields(vb)
                values.append((text(one(v, 1)), signed32(one(v, 2, 0))))
            enums[scope + "." + ename] = Enum(scope + "." + ename, cscope + ename, values)

        def walk(mb, scope, cscope):
            m = fields(mb)
            mname = text(one(m, 1))
            full = scope + "." + mname
            msg = Message(full, cscope + mname, m, syntax, name)
            opts = one(m, 7)
            if opts is not None and one(fields(opts), 7, 0):
                msg.map_entry = True
            if many(m, 6):
                raise SystemExit("sgcl_protoc: %s: extensions are not read" % full)
            messages[full] = msg
            for nb in many(m, 3):
                walk(nb, full, cscope + mname + "_")
            for eb in many(m, 4):
                walk_enum(eb, full, cscope + mname + "_")

        for mb in many(f, 4):
            walk(mb, prefix, "")
        for eb in many(f, 5):
            walk_enum(eb, prefix, "")
        for sb in many(f, 6):
            s = fields(sb)
            methods = []
            for mb in many(s, 2):
                m = fields(mb)
                methods.append((text(one(m, 1)), text(one(m, 2)), text(one(m, 3)), bool(one(m, 5, 0)), bool(one(m, 6, 0))))
            services.append((package, text(one(s, 1)), methods))
        if many(f, 7):
            raise SystemExit("sgcl_protoc: %s: extensions are not read" % name)
    return messages, enums, services, files


def field_info(fb):
    f = fields(fb)
    opts = one(f, 8)
    packed = None
    if opts is not None:
        p = [v for k, _, v in fields(opts) if k == 2]
        if p:
            packed = bool(p[-1])
    return {
        "name": text(one(f, 1)), "number": one(f, 3, 0), "label": one(f, 4, 1), "type": one(f, 5, 0),
        "type_name": text(one(f, 6, b"")), "default": text(one(f, 7)) if one(f, 7) is not None else None,
        "oneof": one(f, 9), "proto3_optional": bool(one(f, 17, 0)), "packed": packed,
    }


def cpp_literal(info, enums):
    d = info["default"]
    t = info["type"]
    if d is None:
        return None
    if t == TYPE_STRING:
        return "string(\"%s\")" % d.replace("\\", "\\\\").replace("\"", "\\\"")
    if t == TYPE_BOOL:
        return d
    if t == TYPE_ENUM:
        return "%s::%s" % (enums[info["type_name"]].cname, ident(d))
    if t in (TYPE_FLOAT, TYPE_DOUBLE):
        if d in ("inf", "-inf", "nan"):
            return {"inf": "__builtin_inf()", "-inf": "-__builtin_inf()", "nan": "__builtin_nan(\"\")"}[d]
        return d + ("f" if t == TYPE_FLOAT and "." in d else "")
    if t == TYPE_BYTES:
        return None   # a byte string's default: left out
    return d


def snake(name):
    out = []
    for i, c in enumerate(name):
        if c.isupper():
            prev = name[i - 1] if i else ""
            nxt = name[i + 1] if i + 1 < len(name) else ""
            if i and (prev.islower() or prev.isdigit() or (prev.isupper() and nxt.islower())):
                out.append("_")
            out.append(c.lower())
        else:
            out.append(c)
    return ident("".join(out))


def generate(messages, enums, services, namespace, out, grpc=False, files_bytes=()):
    order = [m for m in messages.values() if not m.map_entry]
    # by-value dependencies: an optional, a vector, a map or a variant of a message
    deps = {m.full: set() for m in order}

    def value_type(info):
        if info["type"] == TYPE_MESSAGE:
            t = messages[info["type_name"]]
            if t.map_entry:
                vf = [field_info(fb) for fb in many(t.proto, 2)][1]
                return value_type(vf)
            return t.full
        return None

    for m in order:
        for fb in many(m.proto, 2):
            v = value_type(field_info(fb))
            if v:
                deps[m.full].add(v)
    # a topological order; a dependency on a type not yet placed in a cycle
    # is held by a tracked_ptr
    placed, emitted, pointer = set(), [], set()
    state = {}

    def visit(full, stack):
        if full in placed:
            return
        if state.get(full) == 1:
            return
        state[full] = 1
        for d in sorted(deps[full]):
            if state.get(d) == 1:
                pointer.add((full, d))
                continue
            visit(d, stack + [full])
        state[full] = 2
        placed.add(full)
        emitted.append(messages[full])

    for m in sorted(order, key=lambda x: x.full):
        visit(m.full, [])

    w = out.write
    w("//------------------------------------------------------------------------------\n")
    w("// SGCL: a C++20 application platform\n")
    w("// Copyright (c) 2022-2026 Sebastian Nibisz\n")
    w("// SPDX-License-Identifier: Apache-2.0\n")
    w("//------------------------------------------------------------------------------\n")
    w("// Generated by tools/sgcl_protoc.py from .proto files: do not edit.\n")
    w("#pragma once\n\n")
    if grpc:
        w("#include <sgcl/async.h>\n")
    w("#include <sgcl/core.h>\n#include <sgcl/encoding.h>\n")
    if grpc:
        w("#include <sgcl/net/grpc.h>\n")
    w("\n#include <cstdint>\n\n")
    if namespace:
        w("namespace %s {\n" % namespace)
    w("    using namespace sgcl;\n\n")
    for e in sorted(enums.values(), key=lambda x: x.full):
        w("    enum class %s : int32_t {\n" % e.cname)
        seen = set()
        for n, v in e.values:
            if v in seen:
                w("        %s = %d,   // an alias\n" % (ident(n), v))
            else:
                w("        %s = %d,\n" % (ident(n), v))
            seen.add(v)
        w("    };\n\n")
    for m in emitted:
        w("    struct %s;\n" % m.cname)
    w("\n")

    def cpp_type(info, owner):
        t = info["type"]
        if t == TYPE_GROUP:
            raise SystemExit("sgcl_protoc: %s.%s: groups are not read" % (owner.full, info["name"]))
        if t == TYPE_MESSAGE:
            target = messages[info["type_name"]]
            if target.map_entry:
                kf, vf = [field_info(fb) for fb in many(target.proto, 2)]
                return "map<%s, %s>" % (cpp_type(kf, owner), element_type(vf, owner))
            if (owner.full, target.full) in pointer:
                return "tracked_ptr<%s>" % target.cname
            return target.cname
        if t == TYPE_ENUM:
            return enums[info["type_name"]].cname
        return SCALARS[t][0]

    def element_type(info, owner):
        return cpp_type(info, owner)

    def options_of(info, syntax):
        t = info["type"]
        o = ""
        if t in SCALARS:
            o += SCALARS[t][1]
        if info["label"] == 3 and t in PACKABLE:
            packed = info["packed"]
            if packed is None:
                packed = syntax == "proto3"
            if not packed:
                o += ".unpacked()"
        return o

    def map_options(info):
        # a map's entry is a message of its own: its key's and its value's
        # encodings are the entry's fields', not the map field's
        if info["type"] != TYPE_MESSAGE or not messages[info["type_name"]].map_entry:
            return ""
        kf, vf = [field_info(fb) for fb in many(messages[info["type_name"]].proto, 2)]
        o = ""
        for side, f in (("key", kf), ("value", vf)):
            if f["type"] in (TYPE_SINT32, TYPE_SINT64):
                o += ".%s_zigzag()" % side
            elif f["type"] in (TYPE_FIXED32, TYPE_FIXED64, TYPE_SFIXED32, TYPE_SFIXED64):
                o += ".%s_fixed()" % side
        return o

    def enum_names(info):
        if info["type"] != TYPE_ENUM:
            return ""
        e = enums[info["type_name"]]
        top = max(v for _, v in e.values)
        if min(v for _, v in e.values) < 0 or top > 255:
            return ""
        names = [""] * (top + 1)
        for n, v in e.values:
            if not names[v]:
                names[v] = n
        return ".names({%s})" % ", ".join("\"%s\"" % n for n in names)

    bodies = []
    for m in emitted:
        infos = [field_info(fb) for fb in many(m.proto, 2)]
        oneofs = [text(one(fields(ob), 1)) for ob in many(m.proto, 8)]
        w("    struct %s {\n" % m.cname)
        describe = []
        done_oneof = set()
        for info in infos:
            name = ident(info["name"])
            if info["oneof"] is not None and not info["proto3_optional"]:
                k = info["oneof"]
                if k in done_oneof:
                    continue
                done_oneof.add(k)
                members = [i for i in infos if i["oneof"] == k and not i["proto3_optional"]]
                types = ", ".join(cpp_type(i, m) for i in members)
                oname = ident(oneofs[k])
                w("        optional<variant<%s>> %s;\n" % (types, oname))
                describe.append("f.add(\"%s\", %s).oneof({%s}, {%s});" % (oneofs[k], oname, ", ".join("\"%s\"" % i["name"] for i in members),
                                                                            ", ".join(str(i["number"]) for i in members)))
                continue
            t = cpp_type(info, m)
            repeated = info["label"] == 3
            is_map = t.startswith("map<")
            if repeated and not is_map:
                t = "vector<%s>" % t
            elif not repeated and info["type"] == TYPE_MESSAGE and not t.startswith("tracked_ptr<"):
                t = "optional<%s>" % t
            elif not repeated and info["type"] != TYPE_MESSAGE:
                if info["proto3_optional"] or (m.syntax == "proto2" and info["label"] == 1):
                    t = "optional<%s>" % t
            init = ""
            lit = cpp_literal(info, enums)
            if lit is not None and not t.startswith("optional<"):
                init = " = %s" % lit
            elif not t.startswith(("optional<", "vector<", "map<", "string", "tracked_ptr<")) and info["type"] in SCALARS and info["type"] not in (TYPE_STRING, TYPE_BYTES):
                init = " = {}"
            elif info["type"] == TYPE_ENUM and not repeated and not t.startswith("optional<"):
                init = " = {}"
            w("        %s %s%s;\n" % (t, name, init))
            opt = options_of(info, m.syntax) + map_options(info) + enum_names(info)
            if info["label"] == 2:
                opt += ".required()"
            describe.append("f.add(\"%s\", %s).number(%d)%s;" % (info["name"], name, info["number"], opt))
        w("        vector<byte> unknown_fields;\n\n")
        w("        void describe(field_list& f);\n")
        w("    };\n\n")
        bodies.append((m, describe))
    for m, describe in bodies:
        w("    inline void %s::describe(field_list& f) {\n" % m.cname)
        for d in describe:
            w("        %s\n" % d)
        w("        f.keep_unknown(unknown_fields);\n")
        w("    }\n\n")
    for package, name, methods in services:
        full = (package + "." if package else "") + name
        w("    // service %s\n" % full)
        w("    struct %s_service {\n" % name)
        w("        static constexpr const char* name = \"%s\";\n" % full)
        for mname, inp, outp, cs, ss in methods:
            w("        // %s(%s%s) returns (%s%s)\n" % (mname, "stream " if cs else "", inp.lstrip("."), "stream " if ss else "", outp.lstrip(".")))
            w("        static constexpr const char* %s = \"/%s/%s\";\n" % (ident(mname), full, mname))
        if grpc:
            write_grpc(w, messages, methods, files_bytes)
        w("    };\n\n")
    if namespace:
        w("}\n")


def write_grpc(w, messages, methods, files_bytes):
    G = "net::grpc::"
    E = "net::grpc::error"
    O = "const net::grpc::call_options& o = {}"

    def t(full):
        return messages[full].cname

    w("\n        // a client of the service over a channel\n")
    w("        class client {\n        public:\n")
    w("            explicit client(const %schannel& ch) noexcept\n            : _ch(ch) {\n            }\n" % G)
    for mname, inp, outp, cs, ss in methods:
        i, o, n, path = t(inp), t(outp), snake(mname), ident(mname)
        w("\n")
        if not cs and not ss:
            w("            expected<%s, %s> %s(const %s& r, %s) const {\n" % (o, E, n, i, O))
            w("                return _ch.call<%s, %s>(%s, r, o);\n            }\n\n" % (i, o, path))
            w("            async::task<expected<%s, %s>> async_%s(const %s& r, %s) const noexcept {\n" % (o, E, n, i, O))
            w("                return _ch.async_call<%s, %s>(%s, r, o);\n            }\n" % (i, o, path))
        elif ss and not cs:
            w("            %sclient_call<%s, %s> %s(const %s& r, %s) const {\n" % (G, i, o, n, i, O))
            w("                return _ch.server_stream<%s, %s>(%s, r, o);\n            }\n" % (i, o, path))
        else:
            kind = "client_stream" if cs and not ss else "bidi_stream"
            w("            %sclient_call<%s, %s> %s(%s) const {\n" % (G, i, o, n, O))
            w("                return _ch.%s<%s, %s>(%s, o);\n            }\n" % (kind, i, o, path))
    w("\n        private:\n            %schannel _ch;\n        };\n\n" % G)
    w("        // what the program implements: a function per method, the ones left empty unimplemented\n")
    w("        struct handlers {\n")
    for mname, inp, outp, cs, ss in methods:
        i, o, n = t(inp), t(outp), snake(mname)
        if not cs and not ss:
            sig = "async::task<expected<%s, %s>>(%scontext, %s)" % (o, E, G, i)
        elif ss and not cs:
            sig = "async::task<expected<void, %s>>(%scontext, %s, async::channel<%s>)" % (E, G, i, o)
        elif cs and not ss:
            sig = "async::task<expected<%s, %s>>(%scontext, async::channel<%s>)" % (o, E, G, i)
        else:
            sig = "async::task<expected<void, %s>>(%scontext, async::channel<%s>, async::channel<%s>)" % (E, G, i, o)
        w("            function<%s> %s;\n" % (sig, n))
    w("        };\n\n")
    w("        // the descriptors of the files, for the server's reflection\n")
    w("        static void add_descriptors(const %sserver& s) {\n" % G)
    for k, (fname, data) in enumerate(files_bytes):
        w("            static const unsigned char f%d[] = {" % k)
        for j, b in enumerate(data):
            if j % 16 == 0:
                w("\n                ")
            w("0x%02x," % b)
        w("\n            };\n")
        w("            s.add_descriptor(\"%s\", span<const byte>(reinterpret_cast<const byte*>(f%d), sizeof f%d));\n" % (fname, k, k))
    w("        }\n\n")
    w("        // the methods set in h registered, and the descriptors\n")
    w("        static void add_to(const %sserver& s, const handlers& h) {\n" % G)
    w("            add_descriptors(s);\n")
    for mname, inp, outp, cs, ss in methods:
        i, o, n, path = t(inp), t(outp), snake(mname), ident(mname)
        kind = "unary" if not cs and not ss else "server_streaming" if ss and not cs else "client_streaming" if cs and not ss else "bidi_streaming"
        w("            if (h.%s) {\n                s.%s<%s, %s>(%s, h.%s);\n            }\n" % (n, kind, i, o, path, n))
    w("        }\n")


def main():
    ap = argparse.ArgumentParser(description="the C++ of .proto files for sgcl::encoding::protobuf")
    ap.add_argument("-I", dest="includes", action="append", default=[])
    ap.add_argument("--protoc", default=os.environ.get("PROTOC", "protoc"))
    ap.add_argument("--namespace", default=None)
    ap.add_argument("--grpc", action="store_true", help="a client, handlers and add_to of every service (net::grpc)")
    ap.add_argument("-o", dest="output", required=True)
    ap.add_argument("protos", nargs="+")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        desc = os.path.join(tmp, "set.pb")
        cmd = [a.protoc, "--include_imports", "--descriptor_set_out=" + desc]
        cmd += ["-I" + i for i in (a.includes or ["."])]
        cmd += a.protos
        r = subprocess.run(cmd)
        if r.returncode:
            sys.exit(r.returncode)
        with open(desc, "rb") as f:
            fds = f.read()
    messages, enums, services, files = collect(fds)
    namespace = a.namespace
    if namespace is None:
        packages = {p for _, p in files if p}
        namespace = packages.pop().replace(".", "::") if len(packages) == 1 else "proto"
    files_bytes = []
    for fb in many(fields(fds), 1):
        files_bytes.append((text(one(fields(fb), 1, b"")), bytes(fb)))
    with open(a.output, "w") as out:
        generate(messages, enums, services, namespace, out, a.grpc, files_bytes)


if __name__ == "__main__":
    main()
