#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""Every deterministic generator of tools/ run again, its output held to the committed files (DESIGN 917).

RULES section 5: a generator is committed with the files it generates and its
output reproduces them. This script runs each generator of the table below in
a scratch copy of the tree (the files git tracks, cloned with clonefile where
the volume allows it, else copied; the tree's .ucd/ beside it, read only) and
compares what the run writes with the tree, byte for byte:

  - a file the run writes that differs from the tree's, or that the tree does
    not have, is a difference: printed as a unified diff (the first 40 lines;
    a binary file by its sizes);
  - a declared output the run does not write, a file it writes that no output
    of its entry names, a run that fails or does not end within its time, and
    an entry whose tool is missing from tools/ are errors;
  - an entry whose oracle or input is not on this machine (a compiler, a
    library of Homebrew, a module or a data set under ~/Programming/oracles,
    the library built: --lib) is skipped with a line that names what is
    missing; so is one whose input carries a version the committed output was
    not made from (the system's tz database, the OpenSSL that answered, the
    cmark-gfm beside md4c), or whose oracle is ICU (the entry builds and runs
    against Homebrew's icu4c@<major> of the major version the committed output
    names, and is skipped where that keg is not installed), or
    whose oracle is a Python library of the version the committed output names
    (tomllib, configparser: the entry runs under python3.<minor> of that
    version, found on the PATH, and is skipped where there is none), or
    whose tool reads Python's unicodedata (cldr_tables, translit_vectors: the
    entry runs under a python3 or python3.<minor> of the PATH whose
    unicodedata is of the Unicode version tools/unicode_version.py names, and
    is skipped where there is none), and, off macOS, one whose numbers come from the platform's math (math_vectors
    from libm, the venv's linalg, special and stats oracles from numpy and
    scipy over libm and Accelerate), made on macOS.

It runs its commands under /bin/sh and links .ucd/ by a symbolic link: a POSIX
system's tool (the ctests are registered on macOS only; elsewhere untested).
An output written as a pattern (a directory of seeds) is checked only for the
files the run writes: a file under the pattern that the run no longer writes
is not reported.

An output named whole is removed from the copy before the run, so that a
generator that writes a file only when it changed (tools/table_split.py)
writes it again. Beside the table stand, each item with its reason: SKIPPED,
the generators that download (tools/unicode_tables.py) or whose answers come
from a random source they cannot seed (OpenSSL's keys, handshakes and
encapsulations), whose output no run reproduces; NOT_GENERATORS, the tools of
tools/ that write no committed file (the oracles the tests run, the lints, the
gates); KNOWN_DRIFT, the files of an entry known to differ, each a
generator's defect reported for a later package (empty today): printed
as known and not failing, any other file of the entry failing as ever, and a
note when one reproduces again; and ORPHANS, the files that name a generator
of tools/ which writes them no more. Every source file of tools/ (.py .go .c
.cpp .m .swift .java .ts .sh, untracked ones too) is a tool of an entry, of
SKIPPED or of NOT_GENERATORS and of one list only, and every file of sgcl/,
src/, tests/ and benchmarks/ whose first lines say a tool of tools/ generated
it (a line that starts so, or such words beside "do not edit") is an output
of the table or of SKIPPED, or an orphan, whether that tool is still in
tools/ or not: a new generator, a generated file nobody runs again, or one
whose generator was deleted, is an error until it is listed; so is a listed
tool missing from tools/.

    python3 -I tools/generators_check.py [--root TREE] [--only NAME,...] [--list] [-j N]
        [--cxx CXX] [--cxx-flags FLAGS] [--lib LIBSGCL] [--keep DIR]

--only runs the named entries alone (the listings are still checked);
--list prints the table, the skipped and the other tools, and runs nothing;
--cxx and --cxx-flags are the C++ compiler and the flags of the build (the
ctest passes the build's: under tools/brew_clang.cmake the system's libc++),
--lib the built library, which the generators that run the library's side of a
comparison link (without it they are skipped). A library built with a
sanitizer is linked by programs compiled with the same sanitizer, since the
sanitizer's runtime and the link-time tag of the build
(sgcl/core/detail/settings.h) must agree with the library's: the sanitizer
named by SGCL_SANITIZER in the CMakeCache.txt of its build directory (the
directory of --lib or the nearest above it that has one) gives -fsanitize=
and, for the address sanitizer under clang,
-fsanitize-address-use-after-return=never, as the build compiles its units
(the collector scans the real stack for roots), and the -fsanitize and
-fno-sanitize flags of --cxx-flags (a build configured with
-fsanitize=undefined in CMAKE_CXX_FLAGS) go with them; both reach only the
programs that link the library, an oracle being built as it was when its
output was committed; --keep keeps the scratch copies in DIR, for a look at a
difference. Exit status 0 when every entry run reproduces the tree, 1 on a
difference or an error, 2 on bad arguments or a tree it cannot read. The ctest
generators_check runs it over the tree.
"""
import argparse
import concurrent.futures
import ctypes
import difflib
import fnmatch
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time

HOME = os.path.expanduser("~")
ORACLES = os.path.join(HOME, "Programming", "oracles")
HOMEBREW_OPT = "/opt/homebrew/opt"
OPENSSL = "/opt/homebrew/opt/openssl@3"
VENV_MATH = os.path.join(ORACLES, "venv-math", "bin", "python")
FRAMEWORKS = ["ImageIO", "CoreGraphics", "CoreFoundation", "Accelerate", "Security", "CoreServices", "Foundation"]
SOURCE_EXTENSIONS = (".py", ".go", ".c", ".cpp", ".m", ".swift", ".java", ".ts", ".sh")
GENERATED_MARK = re.compile(r"(?i)(generated|written|made)\s+(by|with)\s+(the\s+)?(`?)tools/([A-Za-z0-9_.\-]+)")
GENERATED_LINE = re.compile(r"(?im)^\s*(//|#|\*)\s*(generated|written|made)\s+(by|with)\s+`?tools/([A-Za-z0-9_.\-]+)")


class Gen:
    """One generator run: shell commands in the scratch copy, the outputs they must write."""

    def __init__(self, name, tools, run, outputs, needs=(), env=None, timeout=900, guard=None, contains=(), python=None,
                 unicode=False, icu=None):
        self.name = name
        self.tools = list(tools)          # the files of tools/ the run uses
        self.run = list(run)              # /bin/sh commands, the scratch copy the working directory
        self.outputs = list(outputs)      # paths (fnmatch patterns) of the tree the run writes
        self.needs = list(needs)          # programs on the PATH, absolute paths, "lib" (--lib)
        self.env = dict(env or {})
        self.timeout = timeout
        self.guard = guard                # (root) -> the reason to skip, or None
        self.contains = list(contains)    # (file in {tmp}, file of the tree): the lines inside the file
        self.python = python              # (header, pattern): {python} is the interpreter the header names
        self.unicode = unicode            # {python} is an interpreter whose unicodedata is the tree's Unicode
        self.interpreter = "python3"      # what {python} stands for in the run, chosen by oracle_python
        self.icu = icu                    # a committed output naming the ICU that made it: {icu} is that ICU's prefix
        self.icu_prefix = ""              # what {icu} stands for in the run, chosen by icu_keg


def tz_guard(header, pattern):
    """The system's tz database must be the release the committed file was made from."""

    def guard(root):
        try:
            system = open("/usr/share/zoneinfo/+VERSION").read().strip()
            text = open(os.path.join(root, header), encoding="utf-8", errors="replace").read(4096)
        except OSError as e:
            return "cannot read the tz database's version: %s" % e
        m = re.search(pattern, text)
        if not m:
            return None
        if m.group(1) != system:
            return "the system's tz database is %s, %s was made from %s" % (system, header, m.group(1))
        return None

    return guard


def macos_guard(what):
    """An output made on macOS whose numbers depend on the platform's math (its
    libm, Apple's Accelerate): checked on macOS only, elsewhere skipped with the
    reason (another libm may round a last bit differently)."""

    def guard(root):
        if sys.platform != "darwin":
            return "made on macOS from %s, which another platform may round differently" % what
        return None

    return guard


def version_guard(header, pattern, command):
    """The version a command prints must be the one the committed file names."""

    def guard(root):
        try:
            text = open(os.path.join(root, header), encoding="utf-8", errors="replace").read(4096)
            got = subprocess.run(command, capture_output=True, text=True, timeout=60).stdout
        except (OSError, subprocess.SubprocessError) as e:
            return "cannot ask %s for its version: %s" % (command[0], e)
        m = re.search(pattern, text)
        if m and m.group(1) not in got:
            return "%s is %s, %s was made by %s" % (command[0], got.strip().split(" (")[0], header, m.group(1))
        return None

    return guard


def python_version(exe):
    """The version an interpreter reports ("3.14.3"), or None."""
    try:
        r = subprocess.run([exe, "-I", "-c", "import sys; print(sys.version.split()[0])"],
                           capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        return None
    return r.stdout.strip() if r.returncode == 0 else None


def oracle_python(root, header, pattern):
    """(interpreter, None), or (None, what is missing): the Python whose library
    is the oracle the committed header names (its line "Python 3.14 tomllib"),
    found on the PATH as python3.<minor> or as a python3 of that minor version.
    The oracle tool refuses an interpreter outside its own versions; this finds
    the one the committed table was made by, so that a newer python3 on the
    machine (3.15's tomllib reads TOML 1.1) is not taken for the oracle."""
    try:
        text = open(os.path.join(root, header), encoding="utf-8", errors="replace").read(4096)
    except OSError as e:
        return None, "the committed %s to read its Python's version (%s)" % (header, e)
    m = re.search(pattern, text)
    if not m:
        return None, "the line naming its Python's version in %s" % header
    made = m.group(1)
    minor = ".".join(made.split(".")[:2])
    for name in ("python" + minor, "python3"):
        exe = shutil.which(name)
        if exe:
            got = python_version(exe)
            if got and ".".join(got.split(".")[:2]) == minor:
                return exe, None
    return None, "python%s on the PATH (%s was made by Python %s)" % (minor, header, made)


def tree_unicode(root):
    """The Unicode version tools/unicode_version.py of the tree names ("16.0.0"), or None."""
    try:
        text = open(os.path.join(root, "tools", "unicode_version.py"), encoding="utf-8").read()
    except OSError:
        return None
    m = re.search(r'(?m)^VERSION = "([0-9]+\.[0-9]+\.[0-9]+)"$', text)
    return m.group(1) if m else None


def unicodedata_version(exe):
    """The version of Unicode an interpreter's unicodedata is of ("16.0.0"), or None."""
    try:
        r = subprocess.run([exe, "-I", "-c", "import unicodedata; print(unicodedata.unidata_version)"],
                           capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.SubprocessError):
        return None
    return r.stdout.strip() if r.returncode == 0 else None


def unicode_python(root):
    """(interpreter, None), or (None, what is missing): a Python on the PATH, python3
    or python3.<minor>, whose unicodedata is of the Unicode version the tree's
    tools/unicode_version.py names. The tools that read unicodedata refuse an
    interpreter of another version (a Homebrew upgrade of python3 brings the next
    Unicode); this finds one that writes the tree's tables."""
    want = tree_unicode(root)
    if not want:
        return None, "the line VERSION = \"<x.y.z>\" of tools/unicode_version.py"
    seen = set()
    names = ["python3"]
    for d in os.environ.get("PATH", "").split(os.pathsep):
        try:
            names += sorted(n for n in os.listdir(d) if re.fullmatch(r"python3\.[0-9]+", n))
        except OSError:
            pass
    for name in names:
        exe = shutil.which(name)
        if not exe or os.path.realpath(exe) in seen:
            continue
        seen.add(os.path.realpath(exe))
        if unicodedata_version(exe) == want:
            return exe, None
    return None, "a python3 on the PATH whose unicodedata is Unicode %s (tools/unicode_version.py)" % want


def icu_major(prefix):
    """The major version of the ICU installed at prefix, from its unicode/uvernum.h ("78"), or None."""
    try:
        text = open(os.path.join(prefix, "include", "unicode", "uvernum.h"), encoding="utf-8", errors="replace").read()
    except OSError:
        return None
    m = re.search(r"(?m)^#define U_ICU_VERSION_MAJOR_NUM ([0-9]+)", text)
    return m.group(1) if m else None


def icu_keg(root, header, opt=HOMEBREW_OPT):
    """(prefix, None), or (None, what is missing): Homebrew's ICU of the major
    version the committed header names (its first "ICU <major>"), the keg
    icu4c@<major> under opt, its unicode/uvernum.h of that version. The keg
    icu4c follows the newest ICU (an upgrade of Homebrew moved it from 78 to
    79), whose locale data differs from the one the committed outputs were made
    from; this finds the one that made them."""
    try:
        text = open(os.path.join(root, header), encoding="utf-8", errors="replace").read(4096)
    except OSError as e:
        return None, "the committed %s to read its ICU's version (%s)" % (header, e)
    m = re.search(r"\bICU ([0-9]+)", text)
    if not m:
        return None, "the line naming its ICU's version in %s" % header
    prefix = os.path.join(opt, "icu4c@" + m.group(1))
    if icu_major(prefix) != m.group(1):
        return None, "%s/include/unicode/uvernum.h of ICU %s (%s was made by ICU %s)" % (prefix, m.group(1), header, m.group(1))
    return prefix, None


UNICODE = tree_unicode(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")) or "unknown"
CXX_TOOL = "{cxx} {cxxflags} -std=c++20 -O1"
CXX_LIB = "{cxx} {cxxflags} {sanitize} -std=c++20 -O1 -fvisibility=hidden -fvisibility-inlines-hidden -I."
GO_X_TEXT = os.path.join(HOME, "go", "pkg", "mod", "golang.org", "x", "text@v0.42.0")
# the indexes of the WHATWG Encoding Standard that tools/encoding_single_byte_oracle.go reads (its `names`): each
# needed by name, so that a .ucd/whatwg/ without one (a copy made before they were fetched) skips the entry naming
# the file, never fails it half-way
WHATWG_SINGLE_BYTE = [".ucd/whatwg/index-%s.txt" % n for n in (
    "ibm866", "iso-8859-2", "iso-8859-3", "iso-8859-4", "iso-8859-5", "iso-8859-6", "iso-8859-7", "iso-8859-8",
    "iso-8859-10", "iso-8859-13", "iso-8859-14", "iso-8859-15", "iso-8859-16", "koi8-r", "koi8-u", "macintosh",
    "windows-874", "windows-1250", "windows-1251", "windows-1252", "windows-1253", "windows-1254", "windows-1255",
    "windows-1256", "windows-1257", "windows-1258", "x-mac-cyrillic")]

GENERATORS = [
    # --- protobuf: the stubs of tools/sgcl_protoc.py, protoc reading the .proto files ---
    Gen("sgcl_protoc_test", ["sgcl_protoc.py"],
        ["python3 -I tools/sgcl_protoc.py -I tests/encoding/protobuf -o tests/encoding/protobuf/test.pb.h tests/encoding/protobuf/test.proto"],
        ["tests/encoding/protobuf/test.pb.h"], needs=["protoc"]),
    Gen("sgcl_protoc_test2", ["sgcl_protoc.py"],
        ["python3 -I tools/sgcl_protoc.py -I tests/encoding/protobuf -o tests/encoding/protobuf/test2.pb.h tests/encoding/protobuf/test2.proto"],
        ["tests/encoding/protobuf/test2.pb.h"], needs=["protoc"]),
    Gen("sgcl_protoc_grpc_interop", ["sgcl_protoc.py"],
        ["python3 -I tools/sgcl_protoc.py --grpc -I tests/net/grpc/testdata -o tests/net/grpc/interop.pb.h tests/net/grpc/testdata/interop.proto"],
        ["tests/net/grpc/interop.pb.h"], needs=["protoc"]),
    Gen("protobuf_oracle", ["protobuf_oracle.py"],
        ["python3 -I tools/protobuf_oracle.py > tests/encoding/protobuf_tests.h"],
        ["tests/encoding/protobuf_tests.h"], needs=["protoc"]),

    # --- Python, its standard library or the system's programs ---
    Gen("dotenv_oracle", ["dotenv_oracle.py"],
        ["python3 -I tools/dotenv_oracle.py tests/encoding/dotenv/corpus.env-list > tests/encoding/dotenv_tests.h"],
        ["tests/encoding/dotenv_tests.h"], needs=["bash"]),
    Gen("plist_oracle", ["plist_oracle.py"],
        ["python3 -I tools/plist_oracle.py > tests/encoding/plist_tests.h"],
        ["tests/encoding/plist_tests.h"]),
    Gen("rrule_oracle", ["rrule_oracle.py"],
        ["python3 -I tools/rrule_oracle.py > tests/encoding/rrule_tests.h"],
        ["tests/encoding/rrule_tests.h"]),
    Gen("ini_oracle", ["ini_oracle.py", "ini_written.cpp"],
        [CXX_LIB + " tools/ini_written.cpp {lib} -o {tmp}/ini_written",
         "{tmp}/ini_written > {tmp}/written.ini-list",
         "{python} -I tools/ini_oracle.py tests/encoding/ini/corpus.ini-list {tmp}/written.ini-list > tests/encoding/ini_tests.h"],
        ["tests/encoding/ini_tests.h"], needs=["lib"],
        python=("tests/encoding/ini_tests.h", r"\(Python ([0-9]+\.[0-9]+) configparser\)")),
    Gen("toml_oracle", ["toml_oracle.py", "toml_written.cpp"],
        [CXX_LIB + " tools/toml_written.cpp {lib} -o {tmp}/toml_written",
         "{tmp}/toml_written > {tmp}/written.toml-list",
         "{python} -I tools/toml_oracle.py tests/encoding/toml/corpus.toml-list {tmp}/written.toml-list > tests/encoding/toml_tests.h"],
        ["tests/encoding/toml_tests.h"], needs=["lib"],
        python=("tests/encoding/toml_tests.h", r"\(Python ([0-9]+\.[0-9]+) tomllib\)")),
    Gen("ecdsa_edge_oracle", ["ecdsa_edge_oracle.py"],
        ["python3 -I tools/ecdsa_edge_oracle.py > {tmp}/rows.txt"],
        [], contains=[("rows.txt", "tests/crypto/ecdsa_inverse.cpp")]),
    Gen("ed448_table", ["ed448_table.py"],
        ["python3 -I tools/ed448_table.py > src/crypto/detail/ed448_table.inc",
         "python3 -I tools/ed448_table.py --odd > src/crypto/detail/ed448_odd.inc"],
        ["src/crypto/detail/ed448_table.inc", "src/crypto/detail/ed448_odd.inc"]),
    # the digits of pi from Machin's formula: Blowfish's initial state and the MODP primes (DESIGN 1181)
    Gen("gen_pi_tables", ["gen_pi_tables.py"],
        ["python3 -I tools/gen_pi_tables.py --block {tmp}/blowfish_pi.txt src/net/ssh/detail/modp.h"],
        ["src/net/ssh/detail/modp.h"], contains=[("blowfish_pi.txt", "src/crypto/detail/bcrypt_pbkdf.cpp")]),
    # the ziggurats of math::random from the method's equations alone, the outer edge the root of the closure
    # condition, in 60-digit decimal arithmetic, each double correctly rounded: no platform's libm (DESIGN 1181)
    Gen("gen_ziggurat", ["gen_ziggurat.py"],
        ["python3 -I tools/gen_ziggurat.py sgcl/math/detail/ziggurat.h src/math/detail/ziggurat.cpp"],
        ["sgcl/math/detail/ziggurat.h", "src/math/detail/ziggurat.cpp"]),
    Gen("gen_qr_kanji", ["gen_qr_kanji.py"],
        ["python3 -I tools/gen_qr_kanji.py"],
        ["src/codec/detail/qr_kanji.h", "src/codec/detail/qr_kanji.cpp"]),
    Gen("gen_public_suffix", ["gen_public_suffix.py"],
        ["python3 -I tools/gen_public_suffix.py"],
        ["src/net/http/detail/public_suffix_table.h"]),
    Gen("html_entities", ["html_entities.py"],
        ["python3 -I tools/html_entities.py"],
        ["src/txt/detail/html_entities.h", "src/txt/detail/html_entities.cpp"]),
    Gen("gen_vp8_tables", ["gen_vp8_tables.py"],
        ["python3 -I tools/gen_vp8_tables.py " + os.path.join(ORACLES, "specs", "rfc6386.txt")
         + " src/codec/detail/vp8_tables.h src/codec/detail/vp8_tables.cpp"],
        ["src/codec/detail/vp8_tables.h", "src/codec/detail/vp8_tables.cpp"],
        needs=[os.path.join(ORACLES, "specs", "rfc6386.txt")]),
    Gen("hpack_tables", ["hpack_tables.py"],
        ["python3 -I tools/hpack_tables.py " + os.path.join(ORACLES, "rfc7541", "rfc7541.txt")],
        ["src/net/http/detail/h2/hpack_tables.h"], needs=[os.path.join(ORACLES, "rfc7541", "rfc7541.txt")]),
    Gen("gen_databar_tables", ["gen_databar_tables.py"],
        ["python3 -I tools/gen_databar_tables.py " + os.path.join(ORACLES, "zint", "backend", "rss.h") + " > src/codec/detail/databar_tables.h"],
        ["src/codec/detail/databar_tables.h"], needs=[os.path.join(ORACLES, "zint", "backend", "rss.h")]),
    Gen("gen_pdf417_patterns", ["gen_pdf417_patterns.py", "pdf417_coreimage.m"],
        ["cc -O1 -fobjc-arc tools/pdf417_coreimage.m -framework Foundation -framework CoreImage -framework CoreGraphics -o {tmp}/pdf417_coreimage",
         "python3 -I tools/gen_pdf417_patterns.py {tmp}/pdf417_coreimage"],
        ["src/codec/detail/pdf417_patterns.h", "src/codec/detail/pdf417_patterns.cpp"], needs=["cc", "/System/Library/Frameworks/CoreImage.framework"]),
    # the GS1 General Specifications' PDF read through the system's PDFKit (Python's ctypes; DESIGN 1009)
    Gen("gen_gs1_ais", ["gen_gs1_ais.py"],
        ["python3 -I tools/gen_gs1_ais.py " + os.path.join(ORACLES, "specs", "gs1", "GS1_General_Specifications.pdf")],
        ["src/codec/detail/gs1_ais.h"],
        needs=[os.path.join(ORACLES, "specs", "gs1", "GS1_General_Specifications.pdf"), "/System/Library/Frameworks/PDFKit.framework"]),
    Gen("css_colors_oracle", ["css_colors_oracle.py"],
        ["python3 -I tools/css_colors_oracle.py > tests/txt/css_colors_tests.h"],
        ["tests/txt/css_colors_tests.h"], needs=["textutil"]),
    Gen("html_text_oracle", ["html_text_oracle.py"],
        ["python3 -I tools/html_text_oracle.py > tests/txt/html_text_tests.h"],
        ["tests/txt/html_text_tests.h"], needs=["textutil"]),
    Gen("nist_vectors", ["nist_vectors.py"],
        ["python3 -I tools/nist_vectors.py > tests/math/nist_vectors.h"],
        ["tests/math/nist_vectors.h"], needs=[os.path.join(ORACLES, "nist-strd-nls")]),
    Gen("math_vectors", ["math_vectors.py"],
        ["python3 -I tools/math_vectors.py > tests/math/vectors.h"]
        + ["python3 -I tools/math_vectors.py %s > tests/math/%s_vectors.h" % (m, m)
           for m in ("rational", "statistics", "curves", "algebra", "decimal", "number", "fast")],
        ["tests/math/vectors.h"] + ["tests/math/%s_vectors.h" % m
                                    for m in ("rational", "statistics", "curves", "algebra", "decimal", "number", "fast")],
        guard=macos_guard("math.sin, cos, tan and acos of the platform's libm")),
    Gen("float16_oracle", ["float16_oracle.py", "float16_oracle.swift"],
        ["swiftc -O tools/float16_oracle.swift -o {tmp}/f16", "{tmp}/f16 > {tmp}/f16.txt",
         "python3 -I tools/float16_oracle.py {tmp}/f16.txt > tests/numeric/float16_vectors.h"],
        ["tests/numeric/float16_vectors.h"], needs=["swiftc"]),
    Gen("test_photo", ["test_photo.py"],
        ["python3 -I tools/test_photo.py --seeds tests/codec/fuzz/seeds/jpeg_decode"],
        ["tests/codec/fuzz/seeds/jpeg_decode/*"], needs=["cjpeg", "djpeg"]),

    # --- Python with numpy, scipy and mpmath (the venv of the math oracles) ---
    Gen("math_tables", ["math_tables.py"],
        [shlex.quote(VENV_MATH) + " -I tools/math_tables.py > src/math/math_tables.h"],
        ["src/math/math_tables.h"], needs=[VENV_MATH]),
    Gen("linalg_oracle", ["linalg_oracle.py"],
        [shlex.quote(VENV_MATH) + " -I tools/linalg_oracle.py > tests/math/linalg_vectors.h"],
        ["tests/math/linalg_vectors.h"], needs=[VENV_MATH], guard=macos_guard("numpy and scipy over Accelerate's LAPACK and BLAS")),
    Gen("special_oracle", ["special_oracle.py"],
        [shlex.quote(VENV_MATH) + " -I tools/special_oracle.py > tests/math/special_vectors.h"],
        ["tests/math/special_vectors.h"], needs=[VENV_MATH], guard=macos_guard("scipy.special, numpy and the platform's libm")),
    Gen("stats_oracle", ["stats_oracle.py"],
        [shlex.quote(VENV_MATH) + " -I tools/stats_oracle.py > tests/math/stats_vectors.h"],
        ["tests/math/stats_vectors.h"], needs=[VENV_MATH], guard=macos_guard("scipy.stats, numpy and the platform's libm")),

    # --- the data of Unicode's CLDR, ICU's dictionaries and the tz database, on disk ---
    Gen("cldr_tables", ["cldr_tables.py"],
        ["{python} -I tools/cldr_tables.py --all > {tmp}/cldr_tables.log"],
        ["src/txt/detail/cldr_*.h", "src/txt/detail/cldr_*.cpp", "sgcl/txt/detail/cldr_numbers.h", "src/txt/*.cpp",
         "src/txt/spell/*.cpp", "src/txt/names/*.cpp", "sgcl/txt/spell/*.h", "sgcl/txt/names/*.h", "src/txt/names/detail/*.h",
         "src/time/detail/cldr_dates.h", "src/time/detail/*.cpp", "src/time/*.cpp", "sgcl/time/detail/cldr_calendars.h",
         "tests/txt/cldr_plural_samples.h"],
        needs=[".ucd/%s/cldr-common-46.0.zip" % UNICODE], unicode=True),
    Gen("cldr_transforms", ["cldr_transforms.py"],
        ["python3 -I tools/cldr_transforms.py"],
        ["src/txt/detail/cldr_transforms.h", "src/txt/detail/cldr_transforms.cpp"],
        needs=[".ucd/%s/cldr-common-46.0.zip" % UNICODE, ".ucd/%s/PropList.txt" % UNICODE]),
    Gen("dictionary_tables", ["dictionary_tables.py", "dictionary_extract.cpp", "segment_oracle.cpp"],
        [CXX_TOOL + " -I{icu}/include tools/segment_oracle.cpp -L{icu}/lib -licuuc -licudata -o {tmp}/segment_oracle",
         "DYLD_LIBRARY_PATH={icu}/lib python3 -I tools/dictionary_tables.py --icu-oracle={tmp}/segment_oracle > {tmp}/dictionary_tables.log"],
        ["sgcl/txt/dictionaries/*.h", "src/txt/dictionaries/*.cpp", "tests/txt_dictionaries/segment_icu_tests.h"],
        needs=[".ucd/icu-dictionaries"], icu="tests/txt_dictionaries/segment_icu_tests.h"),
    Gen("tz_tables", ["tz_tables.py"],
        ["python3 -I tools/tz_tables.py > {tmp}/tz_tables.log"],
        ["sgcl/time/detail/tzdata_tables.h", "src/time/detail/tzdata_tables.cpp", "src/time/detail/windows_zones.h",
         "src/time/detail/windows_zones.cpp"],
        needs=["/usr/share/zoneinfo/+VERSION", ".ucd/%s/cldr-common-46.0.zip" % UNICODE],
        guard=tz_guard("sgcl/time/detail/tzdata_tables.h", r'Version\[\] = "([0-9a-z]+)"')),

    # --- Go's standard library ---
    Gen("asn1_oracle", ["asn1_oracle.go"], ["go run tools/asn1_oracle.go > tests/encoding/asn1_tests.h"],
        ["tests/encoding/asn1_tests.h"], needs=["go"]),
    Gen("csv_oracle", ["csv_oracle.go"], ["go run tools/csv_oracle.go > tests/encoding/csv_tests.h"],
        ["tests/encoding/csv_tests.h"], needs=["go"]),
    Gen("duration_oracle", ["duration_oracle.go"], ["go run tools/duration_oracle.go > tests/core/duration_cases.h"],
        ["tests/core/duration_cases.h"], needs=["go"]),
    Gen("encoding_oracle", ["encoding_oracle.go"], ["go run tools/encoding_oracle.go > tests/encoding/encoding_tests.h"],
        ["tests/encoding/encoding_tests.h"], needs=["go", os.path.join(ORACLES, "rfc7468", "rfc7468.txt")]),
    Gen("hash_oracle", ["hash_oracle.go"], ["go run tools/hash_oracle.go > tests/hash/hash_vectors.h"],
        ["tests/hash/hash_vectors.h"], needs=["go"]),
    Gen("ip_oracle", ["ip_oracle.go"], ["go run tools/ip_oracle.go > tests/net/ip_oracle.h"],
        ["tests/net/ip_oracle.h"], needs=["go"]),
    Gen("json_oracle", ["json_oracle.go"], ["go run tools/json_oracle.go > tests/encoding/json_tests.h"],
        ["tests/encoding/json_tests.h"], needs=["go", os.path.join(ORACLES, "JSONTestSuite")]),
    Gen("jump_oracle", ["jump_oracle.go"], ["go run tools/jump_oracle.go > tests/hash/jump_vectors.h"],
        ["tests/hash/jump_vectors.h"], needs=["go"]),
    Gen("math_float_oracle", ["math_float_oracle.go"], ["go run tools/math_float_oracle.go > tests/math/float_vectors.h"],
        ["tests/math/float_vectors.h"], needs=["go"]),
    Gen("math_oracle", ["math_oracle.go"], ["go run tools/math_oracle.go > tests/math/random_vectors.h"],
        ["tests/math/random_vectors.h"], needs=["go"]),
    Gen("math_primes_oracle", ["math_primes_oracle.go"], ["go run tools/math_primes_oracle.go > tests/math/prime_vectors.h"],
        ["tests/math/prime_vectors.h"], needs=["go"]),
    Gen("mime_oracle", ["mime_oracle.go"], ["go run tools/mime_oracle.go > tests/encoding/mime_tests.h"],
        ["tests/encoding/mime_tests.h"], needs=["go"]),
    Gen("random_dist_oracle", ["random_dist_oracle.go"],
        ["go run tools/random_dist_oracle.go > tests/math/random_dist_vectors.h"],
        ["tests/math/random_dist_vectors.h"], needs=["go"]),
    Gen("replacer_oracle", ["replacer_oracle.go"], ["go run tools/replacer_oracle.go > tests/txt/replacer_cases.h"],
        ["tests/txt/replacer_cases.h"], needs=["go"]),
    Gen("route_oracle", ["route_oracle.go"], ["go run tools/route_oracle.go > tests/net/http/route_oracle.h"],
        ["tests/net/http/route_oracle.h"], needs=["go"]),
    Gen("slog_oracle", ["slog_oracle.go"], ["go run tools/slog_oracle.go > tests/slog/oracle_cases.h"],
        ["tests/slog/oracle_cases.h"], needs=["go"]),
    Gen("stencil_oracle", ["stencil_oracle.go"], ["go run tools/stencil_oracle.go > tests/txt/stencil_tests.h"],
        ["tests/txt/stencil_tests.h"], needs=["go"]),
    Gen("stencil_set_oracle", ["stencil_set_oracle.go"],
        ["go run tools/stencil_set_oracle.go > tests/txt/stencil_set_tests.h"],
        ["tests/txt/stencil_set_tests.h"], needs=["go"]),
    Gen("time_oracle", ["time_oracle.go"],
        ["go build -o {tmp}/time_oracle tools/time_oracle.go",
         "{tmp}/time_oracle > tests/time/date_cases.h",
         "{tmp}/time_oracle datetimes > tests/time/datetime_cases.h",
         "{tmp}/time_oracle text > tests/time/text_cases.h"],
        ["tests/time/date_cases.h", "tests/time/datetime_cases.h", "tests/time/text_cases.h"], needs=["go"]),
    Gen("time_oracle_zones", ["time_oracle.go"],
        ["go run tools/time_oracle.go zones > tests/time/zone_cases.h"],
        ["tests/time/zone_cases.h"], needs=["go", "/usr/share/zoneinfo/+VERSION"],
        guard=tz_guard("tests/time/zone_cases.h", r'ZoneVersion = "([0-9a-z]+)"')),
    Gen("url_oracle", ["url_oracle.go"],
        ["go run tools/url_oracle.go " + os.path.join(ORACLES, "wpt-url") + " > tests/net/url_oracle.h"],
        ["tests/net/url_oracle.h"], needs=["go", os.path.join(ORACLES, "wpt-url")]),
    Gen("xml_oracle", ["xml_oracle.go"], ["go run tools/xml_oracle.go > tests/encoding/xml_go_tests.h"],
        ["tests/encoding/xml_go_tests.h"], needs=["go", os.path.join(ORACLES, "xmlconf")]),
    Gen("encoding_cjk_oracle", ["encoding_cjk_oracle.go"],
        ["mkdir -p {tmp}/cjk && cp tools/encoding_cjk_oracle.go {tmp}/cjk/main.go",
         "printf 'module cjk\\n\\ngo 1.27.1\\n\\nrequire golang.org/x/text v0.42.0\\n' > {tmp}/cjk/go.mod",
         "(cd {tmp}/cjk && GOFLAGS=-mod=mod GOPROXY=off go run . " + shlex.quote(os.path.join(GO_X_TEXT, "encoding", "testdata"))
         + " {root}/.ucd/whatwg) > tests/txt/encoding_cjk_tests.h"],
        ["tests/txt/encoding_cjk_tests.h"], needs=["go", GO_X_TEXT, ".ucd/whatwg"]),
    Gen("encoding_single_byte_oracle", ["encoding_single_byte_oracle.go"],
        ["mkdir -p {tmp}/sb && cp tools/encoding_single_byte_oracle.go {tmp}/sb/main.go",
         "printf 'module sb\\n\\ngo 1.27.1\\n\\nrequire golang.org/x/text v0.42.0\\n' > {tmp}/sb/go.mod",
         "(cd {tmp}/sb && GOFLAGS=-mod=mod GOPROXY=off go run . {root}/.ucd/whatwg) > tests/txt/encoding_single_byte_tests.h"],
        ["tests/txt/encoding_single_byte_tests.h"], needs=["go", GO_X_TEXT] + WHATWG_SINGLE_BYTE),
    Gen("hash_seeded_oracle", ["hash_seeded_oracle.go"],
        ["(cd " + shlex.quote(os.path.join(ORACLES, "hash-go")) + " && GOMODCACHE=" + shlex.quote(os.path.join(ORACLES, "go-mod"))
         + " GOFLAGS=-mod=mod GOPROXY=off CGO_CFLAGS=" + shlex.quote("-I%s -I%s" % (os.path.join(ORACLES, "xxhash"), os.path.join(ORACLES, "siphash")))
         + " go run {root}/tools/hash_seeded_oracle.go) > tests/hash/seeded_vectors.h"],
        ["tests/hash/seeded_vectors.h"],
        needs=["go", os.path.join(ORACLES, "hash-go", "go.mod"), os.path.join(ORACLES, "go-mod"),
               os.path.join(ORACLES, "xxhash", "xxhash.h"), os.path.join(ORACLES, "siphash", "siphash.c")]),

    # --- C and C++ against the system's and Homebrew's libraries ---
    Gen("c14n_oracle", ["c14n_oracle.c"],
        ["clang tools/c14n_oracle.c -I$(xcrun --show-sdk-path)/usr/include/libxml2 -lxml2 -o {tmp}/c14n_oracle",
         "{tmp}/c14n_oracle > tests/encoding/c14n_tests.h"],
        ["tests/encoding/c14n_tests.h"], needs=["clang", "xcrun"]),
    Gen("xpath_oracle", ["xpath_oracle.c"],
        ["clang tools/xpath_oracle.c -I$(xcrun --show-sdk-path)/usr/include/libxml2 -lxml2 -o {tmp}/xpath_oracle",
         "{tmp}/xpath_oracle > tests/encoding/xpath_tests.h"],
        ["tests/encoding/xpath_tests.h"], needs=["clang", "xcrun"]),
    Gen("gen_brotli_dictionary", ["gen_brotli_dictionary.py"],
        ["python3 -I tools/gen_brotli_dictionary.py " + os.path.join(ORACLES, "specs", "rfc", "rfc7932.txt")
         + " sgcl/compress/detail/brotli_dictionary.h src/compress/detail/brotli_dictionary.cpp"],
        ["sgcl/compress/detail/brotli_dictionary.h", "src/compress/detail/brotli_dictionary.cpp"],
        needs=[os.path.join(ORACLES, "specs", "rfc", "rfc7932.txt")]),
    Gen("pkits_table", ["pkits_table.py"],
        ["python3 -I tools/pkits_table.py " + os.path.join(ORACLES, "pkits", "PKITS.pdf") + " " + os.path.join(ORACLES, "pkits", "PKITS_data.zip")
         + " tests/crypto/x509_pkits_table.h"],
        ["tests/crypto/x509_pkits_table.h"],
        needs=[os.path.join(ORACLES, "pkits", "PKITS.pdf"), os.path.join(ORACLES, "pkits", "PKITS_data.zip")]),
    Gen("murmur3_oracle", ["murmur3_oracle.c"],
        ["cc -O2 -I/opt/homebrew/opt/ffmpeg/include tools/murmur3_oracle.c -L/opt/homebrew/opt/ffmpeg/lib -lavutil -o {tmp}/murmur3_oracle",
         "{tmp}/murmur3_oracle > tests/hash/murmur3_vectors.h"],
        ["tests/hash/murmur3_vectors.h"], needs=["cc", "/opt/homebrew/opt/ffmpeg/include"]),
    Gen("xxhash_oracle", ["xxhash_oracle.c"],
        ["cc -O2 -I/opt/homebrew/opt/xxhash/include tools/xxhash_oracle.c -L/opt/homebrew/opt/xxhash/lib -lxxhash -o {tmp}/xxhash_oracle",
         "{tmp}/xxhash_oracle > tests/hash/xxhash_vectors.h"],
        ["tests/hash/xxhash_vectors.h"], needs=["cc", "/opt/homebrew/opt/xxhash/include"]),
    Gen("calendar_oracle", ["calendar_oracle.cpp"],
        [CXX_TOOL + " -I{icu}/include tools/calendar_oracle.cpp -L{icu}/lib -licuuc -licui18n -o {tmp}/calendar_oracle",
         "{tmp}/calendar_oracle table > sgcl/time/detail/umalqura.h",
         "{tmp}/calendar_oracle persian > sgcl/time/detail/persian.h",
         "{tmp}/calendar_oracle cases > tests/time/calendar_cases.h"],
        ["sgcl/time/detail/umalqura.h", "sgcl/time/detail/persian.h", "tests/time/calendar_cases.h"],
        icu="sgcl/time/detail/umalqura.h"),
    Gen("spell_units_oracle", ["spell_units_oracle.cpp"],
        [CXX_TOOL + " -I{icu}/include tools/spell_units_oracle.cpp -L{icu}/lib -licuuc -licui18n -o {tmp}/spell_units_oracle",
         "{tmp}/spell_units_oracle spell > tests/txt/spell_cases.h",
         "{tmp}/spell_units_oracle units > tests/txt/units_cases.h"],
        ["tests/txt/spell_cases.h", "tests/txt/units_cases.h"], icu="tests/txt/spell_cases.h"),
    Gen("time_parse_oracle", ["time_parse_oracle.cpp"],
        [CXX_TOOL + " -DONLY_C_LOCALE=1 -I " + shlex.quote(os.path.join(ORACLES, "date", "include"))
         + " tools/time_parse_oracle.cpp -o {tmp}/time_parse_oracle",
         "{tmp}/time_parse_oracle > tests/time/parse_cases.h"],
        ["tests/time/parse_cases.h"], needs=[os.path.join(ORACLES, "date", "include", "date", "date.h")]),
    Gen("tls12_prf_oracle", ["tls12_prf_oracle.cpp"],
        [CXX_TOOL + " -I%s/include tools/tls12_prf_oracle.cpp -L%s/lib -lcrypto -o {tmp}/tls12_prf_oracle" % (OPENSSL, OPENSSL),
         "{tmp}/tls12_prf_oracle > tests/net/tls12_prf_vectors.h"],
        ["tests/net/tls12_prf_vectors.h"], needs=[OPENSSL + "/include", OPENSSL + "/bin/openssl"],
        guard=version_guard("tests/net/tls12_prf_vectors.h", r"\((OpenSSL [0-9][^)]*)\)", [OPENSSL + "/bin/openssl", "version"])),
    Gen("yaml_oracle", ["yaml_oracle.cpp"],
        [CXX_LIB + " -I/opt/homebrew/opt/libyaml/include tools/yaml_oracle.cpp /opt/homebrew/opt/libyaml/lib/libyaml.a {lib} -o {tmp}/yaml_oracle",
         "{tmp}/yaml_oracle tests/encoding/yaml/corpus.yaml-list > tests/encoding/yaml_tests.h"],
        ["tests/encoding/yaml_tests.h"], needs=["lib", "/opt/homebrew/opt/libyaml/lib/libyaml.a"]),

    # --- an oracle and the library's side, the cases both answer alike ---
    Gen("cldr_vectors", ["cldr_vectors.py", "cldr_oracle.cpp", "cldr_driver.cpp"],
        [CXX_TOOL + " -I{icu}/include tools/cldr_oracle.cpp -L{icu}/lib -licuuc -licui18n -o {tmp}/cldr_oracle",
         CXX_LIB + " tools/cldr_driver.cpp {lib} -o {tmp}/cldr_driver",
         CXX_LIB + " -DSGCL_CLDR_NAMES tools/cldr_driver.cpp {lib} -o {tmp}/cldr_names_driver",
         "python3 -I tools/cldr_vectors.py {tmp}/cldr_oracle {tmp}/cldr_driver > {tmp}/cldr_vectors.log",
         "python3 -I tools/cldr_vectors.py {tmp}/cldr_oracle {tmp}/cldr_driver {tmp}/cldr_names_driver >> {tmp}/cldr_vectors.log"],
        ["tests/txt/cldr_vectors.h", "tests/time/cldr_date_vectors.h", "tests/txt/cldr_names_vectors.h"],
        needs=["lib"], icu="tests/txt/cldr_vectors.h"),
    Gen("message_vectors", ["message_vectors.py", "message_oracle.cpp", "message_driver.cpp"],
        [CXX_TOOL + " -I{icu}/include tools/message_oracle.cpp -L{icu}/lib -licuuc -licui18n -o {tmp}/message_oracle",
         CXX_LIB + " tools/message_driver.cpp {lib} -o {tmp}/message_driver",
         "python3 -I tools/message_vectors.py {tmp}/message_oracle {tmp}/message_driver {tmp} > tests/txt/message_vectors.h"],
        ["tests/txt/message_vectors.h"], needs=["lib"], icu="tests/txt/message_vectors.h"),
    Gen("translit_vectors", ["translit_vectors.py", "translit_oracle.cpp"],
        [CXX_TOOL + " -I{icu}/include tools/translit_oracle.cpp -L{icu}/lib -licuuc -licui18n -o {tmp}/translit_oracle",
         "{python} -I tools/translit_vectors.py {tmp}/translit_oracle > tests/txt/translit_tests.h"],
        ["tests/txt/translit_tests.h"], needs=[".ucd/%s/Scripts.txt" % UNICODE], unicode=True,
        icu="tests/txt/translit_tests.h"),
    Gen("html_vectors", ["html_vectors.py", "html_oracle.c", "html_driver.cpp"],
        ["cc -O1 -I/opt/homebrew/opt/gumbo-parser/include tools/html_oracle.c -L/opt/homebrew/opt/gumbo-parser/lib -lgumbo -o {tmp}/html_oracle",
         CXX_LIB + " tools/html_driver.cpp {lib} -o {tmp}/html_driver",
         "python3 -I tools/html_vectors.py {tmp}/html_oracle {tmp}/html_driver {tmp} > tests/txt/html_vectors.h"],
        ["tests/txt/html_vectors.h"], needs=["lib", "cc", "/opt/homebrew/opt/gumbo-parser/include"]),
    Gen("html_stencil_vectors", ["html_stencil_vectors.py", "html_stencil_oracle.go", "html_stencil_driver.cpp"],
        ["go build -o {tmp}/html_stencil_oracle tools/html_stencil_oracle.go",
         CXX_LIB + " tools/html_stencil_driver.cpp {lib} -o {tmp}/html_stencil_driver",
         "python3 -I tools/html_stencil_vectors.py {tmp}/html_stencil_oracle {tmp}/html_stencil_driver {tmp} > tests/txt/html_stencil_vectors.h"],
        ["tests/txt/html_stencil_vectors.h"], needs=["lib", "go"]),
    Gen("markdown_vectors", ["markdown_vectors.py", "markdown_driver.cpp"],
        [CXX_LIB + " tools/markdown_driver.cpp {lib} -o {tmp}/markdown_driver",
         "python3 -I tools/markdown_vectors.py {tmp}/markdown_driver \"$(command -v md2html)\" \"$(command -v cmark-gfm)\" > tests/txt/markdown_vectors.h"],
        ["tests/txt/markdown_vectors.h"], needs=["lib", "md2html", "cmark-gfm"],
        guard=version_guard("tests/txt/markdown_vectors.h", r"\((0\.[0-9]+\.[0-9]+\.gfm\.[0-9]+)", ["cmark-gfm", "--version"])),
    Gen("tab_vectors", ["tab_vectors.py", "tab_oracle.go", "tab_driver.cpp"],
        ["go build -o {tmp}/tab_oracle tools/tab_oracle.go",
         CXX_LIB + " tools/tab_driver.cpp {lib} -o {tmp}/tab_driver",
         "python3 -I tools/tab_vectors.py {tmp}/tab_driver {tmp}/tab_oracle > tests/txt/tab_vectors.h"],
        ["tests/txt/tab_vectors.h"], needs=["lib", "go"]),
    Gen("diff_vectors", ["diff_vectors.py", "diff_driver.cpp"],
        [CXX_LIB + " tools/diff_driver.cpp {lib} -o {tmp}/diff_driver",
         "mkdir -p {tmp}/work && python3 -I tools/diff_vectors.py {tmp}/diff_driver {tmp}/work > tests/txt/diff_vectors.h"],
        ["tests/txt/diff_vectors.h"], needs=["lib", "/usr/bin/patch", "git"]),
    Gen("distance_vectors", ["distance_vectors.py", "distance_driver.cpp"],
        [CXX_LIB + " tools/distance_driver.cpp {lib} -o {tmp}/distance_driver",
         "python3 -I tools/distance_vectors.py {tmp}/distance_driver > tests/txt/distance_vectors.h"],
        ["tests/txt/distance_vectors.h"], needs=["lib"]),
    Gen("gettext_vectors", ["gettext_vectors.py", "gettext_oracle.c"],
        ["cc -I/opt/homebrew/opt/gettext/include tools/gettext_oracle.c -L/opt/homebrew/opt/gettext/lib -lintl -o {tmp}/gettext_oracle",
         "mkdir -p {tmp}/work && python3 -I tools/gettext_vectors.py {tmp}/gettext_oracle {tmp}/work > tests/txt/catalog_vectors.h"],
        ["tests/txt/catalog_vectors.h"], needs=["cc", "msgfmt", "/opt/homebrew/opt/gettext/include"]),

    # --- Java, Deno and the shell ---
    Gen("period_oracle", ["period_oracle.java"],
        ["/opt/homebrew/opt/openjdk/bin/java tools/period_oracle.java > tests/time/period_cases.h"],
        ["tests/time/period_cases.h"], needs=["/opt/homebrew/opt/openjdk/bin/java"]),
    Gen("json5_oracle", ["json5_oracle.ts"],
        ["deno run tools/json5_oracle.ts > tests/encoding/json5_tests.h"],
        ["tests/encoding/json5_tests.h"], needs=["deno"]),
    Gen("tls_client_identities", ["tls_client_identities.sh"],
        ["sh tools/tls_client_identities.sh > tests/net/tls_client_identities.h"],
        ["tests/net/tls_client_identities.h"], needs=["xxd"]),
]

# Generators whose output no run reproduces, with the reason; their outputs are
# listed so that the check of generated files knows them.
SKIPPED = {
    "unicode_tables.py": ("it downloads the UCD files it reads into .ucd/<version>/ (RULES section 1: agents never "
                          "download; the coordinator runs it)",
                          ["sgcl/core/detail/unicode_tables.h", "sgcl/txt/detail/*_tables.h",
                           "sgcl/txt/bidi.h", "sgcl/txt/encoding.h", "sgcl/txt/identifier.h", "sgcl/txt/properties.h",
                           "sgcl/txt/collation/*.h", "sgcl/txt/encodings/*.h", "src/txt/detail/*_tables.cpp", "src/txt/collation/*.cpp",
                           "src/txt/encodings/*.cpp", "tests/core/case_folding_tests.h"]
                          + ["tests/txt/%s_tests.h" % t for t in ("bidi", "break", "case", "collate_icu", "collate_locale",
                                                                   "collate_option", "collate", "encoding", "identifier", "idna",
                                                                   "normalization", "regex")]),
    "collate_oracle.cpp": ("ICU's side of tools/unicode_tables.py --icu-oracle, run by that generator alone", []),
    "tls_key_share_oracle.cpp": ("the peer's key pairs (EVP_PKEY_Q_keygen) and the encapsulation of the hybrid group "
                                 "X25519MLKEM768 draw from OpenSSL's own generator, which the oracle cannot seed, and the "
                                 "header names the OpenSSL that ran",
                                 ["tests/net/tls_key_share_vectors.h"]),
    "tls_record_oracle.cpp": ("real sessions of OpenSSL with itself: their key shares, randoms and so their traffic "
                              "secrets and records come from OpenSSL's own generator, new on every run, and the header "
                              "names the OpenSSL that ran",
                              ["tests/net/tls_record_vectors.h"]),
    "tls_schedule_oracle.cpp": ("its real handshakes' randoms and key shares come from OpenSSL's own generator, new on "
                                "every run (the chain's inputs, RAND_bytes too, could be seeded; the handshakes cannot), "
                                "and the header names the OpenSSL that ran",
                                ["tests/net/tls_schedule_vectors.h"]),
    "tls_server_identities.sh": ("openssl genpkey makes new keys, and so new certificates, on every run (RSA's key "
                                 "generation takes no seed)",
                                 ["tests/net/tls_server_identities.h"]),
    "tls_testdata.sh": ("OpenSSL makes new keys (and so new certificates) on every run", ["tests/net/tls_testdata/*"]),
    "tls_client_testdata.sh": ("OpenSSL makes new keys (and so new certificates) on every run", ["tests/net/tls_testdata/*"]),
    "compress_sample.py": ("it reads the repository's git objects at a fixed commit, which the scratch copy of the tree "
                           "does not carry; its own --check makes both samples again and asserts the committed bytes "
                           "and their sha256 (DESIGN 1527)",
                           ["tests/compress/data/pages.txt", "tests/compress/data/source.txt"]),
}

# The tools that write no committed file, with what they are.
NOT_GENERATORS = {
    "generators_check.py": "this check",
    "merge_blob_check.py": "a gate: reads a merge commit, writes no committed file",
    "include_spelling.py": "a lint and the respelling of include lines (its ctest)",
    "include_cleaner.py": "a lint and the fixing of include lines by clang-include-cleaner (its ctest include_cleaner)",
    "lint_docs.py": "a lint (its ctest)", "lint_handles.py": "a lint (its ctest)", "lint_rules_grep.py": "a lint (its ctest)",
    "lint_shared_ptr.py": "a lint (its ctest)", "lint_sim.py": "a lint", "lint_std_hash.py": "a lint",
    "lint_public_text.py": "a lint (its ctests lint_public_text and lint_public_text_test)",
    "fuzz_seed_paths.py": "rewrites a home path out of committed fuzz seeds in place, once, an editing tool that "
                          "asserts what it did (its ctest fuzz_seed_test); nothing a run makes again",
    "fuzz_seed_owners.py": "rewrites an account's name out of the owner fields of committed tar fuzz seeds in place, "
                           "once, an editing tool that asserts what it did (its ctest fuzz_seed_test); nothing a run "
                           "makes again",
    "rules_lint.py": "a lint (its ctest)", "progress_check.py": "the merge gate's check of a progress file",
    "run_blocks.py": "runs the programs of the docs' pages", "run_blocks_servers.cpp": "the brokers run_blocks.py starts",
    "header_budget.py": "a gate over the public headers", "inline_audit.py": "a gate over the public headers",
    "layout_asserts.py": "writes and checks layout asserts in place (its own --check ctest)",
    "move_bodies.py": "moves function bodies between files, an editing tool", "shared_exports.py": "a gate (its ctest)",
    "gcc_check.py": "a gate (its ctest)", "table_split.py": "a module the generators import",
    "unicode_version.py": "a module the generators of Unicode's and CLDR's tables import: the tree's Unicode version",
    "single_byte_tables_diff.py": "compares the single byte tables of txt at two commits, prints the differences",
    "coro_stack_spill.py": "an analysis of compiled objects (its ctest)",
    "markdown_oracle.c": "md4c's md_html over a hex stream, which tools/markdown_vectors.py may take in place of "
                         "md2html for the CommonMark and GitHub dialects; the generator of the committed header needs "
                         "md2html, for the dialect without the extended autolinks too",
    "overflow_ignorelist_check.py": "a check of tools/overflow_ignorelist.txt against the objects of an "
                                    "integer-overflow build, writes no file (its ctest)",
    "overflow_reports.py": "reads the reports of an integer-overflow run against tools/overflow_known.txt, writes no "
                           "file (its ctest)",
    "codec_oracle.c": "an oracle the codec tests build and run", "codec_oracle.go": "an oracle the codec tests build and run",
    "codec_oracle_barcode.m": "an oracle the codec tests build and run",
    "codec_oracle_float.c": "an oracle the codec tests build and run", "codec_oracle_heif.c": "an oracle the codec tests build and run",
    "codec_oracle_metadata.c": "an oracle the codec tests build and run", "codec_oracle_qr.m": "an oracle the codec tests build and run",
    "codec_oracle_webp.go": "an oracle the codec tests build and run", "zint_oracle.c": "an oracle the barcode tests run (SGCL_ZINT_ORACLE)",
    "dns_oracle.go": "an oracle the net tests build and run", "dns_secure_oracle.go": "an oracle the net tests build and run",
    "doh_oracle.go": "an oracle the net tests build and run", "h2_oracle.go": "an oracle the net tests build and run",
    "multicast_oracle.go": "an oracle the net tests build and run", "svcb_oracle.go": "an oracle the net tests build and run",
    "tls_ocsp_oracle.go": "an oracle the net tests build and run", "tls_oracle.go": "an oracle the net tests build and run",
    "json_fuzz.go": "writes a corpus to a scratch file for JsonFuzz_Tests.AgainstGo (SGCL_JSON_FUZZ), nothing committed",
    "mlkem_oracle.cpp": "a differential run against OpenSSL that prints a hash, nothing committed",
    "mlkem_oracle.go": "Go's side of the ML-KEM differential run: prints a hash, nothing committed",
    "jpeg_dc_only_proof.cpp": "an exhaustive proof that prints its result, nothing committed",
    "build_request.py": "the build seat's client (its ctest build_seat_test)",
    "build_seat.py": "the build seat's runner, builds and runs for the packages, writes no committed file",
    "drop_unclosed.py": "a gate: the types the drop harness must cover, held to tests/drop/table.cpp by --check",
    "proof_ast.py": "a module the proof tools import", "proof_check.py": "a gate over a class's proof file (its ctest)",
    "proof_lean.py": "builds and runs the proofs' Lean project outside the tree, nothing committed (its ctests)",
    "proof_mutants.py": "the mutants of a proof, run and reported, nothing committed (its ctest)",
    "proof_sizes.py": "obligations z3 decides, reported, nothing committed (its ctest)",
    "proof_sizes_exec.py": "the verdicts of proof_sizes.py checked by execution, nothing committed (its ctest)",
    "proof_tie.py": "a gate over a class's proof (its ctest)",
    "run_capped.py": "a command under a cap of memory and time (a module proof_lean.py imports), writes no file",
    "secret_surface.py": "a gate: the functions holding a secret, held to tests/crypto/secret_surface.cpp by --check",
    "unit_memo.py": "a module the gates import (the memo of a unit's output)",
    "unit_memo_alphabet.py": "prints the table unit_memo_test's case 21 holds, compared by its own --check (two "
                             "compilers); writes no file",
}

# The differences known, each a generator's defect reported for a later
# package, with what the run writes and the fix: printed as known, not failing;
# one that reproduces again is a note to take it out of the list, and a
# difference in any other file of the entry fails as ever. Empty since DESIGN
# 917 fixed the six generators found on 2026-10-31.
KNOWN_DRIFT = {
}

# Files that say a generator of tools/ wrote them where no generator of the tree
# writes them any more, with the reason: a finding for a later package, listed
# here so that the check names it without failing on it. Empty since DESIGN 1181
# gave the ziggurat's tables a generator again (tools/gen_ziggurat.py, written
# from the method's equations).
ORPHANS = {
}

SKIP_DIRS = {".git", ".ucd", "external"}


def git_files(root, *flags):
    r = subprocess.run(["git", "-C", root, "ls-files", "-z"] + list(flags), capture_output=True)
    if r.returncode:
        return None
    return [f.decode("utf-8", "surrogateescape") for f in r.stdout.split(b"\0") if f]


def main_tree(root):
    """The tree whose .ucd/ a worktree reads: its own, else the main worktree's."""
    if os.path.isdir(os.path.join(root, ".ucd")):
        return root
    r = subprocess.run(["git", "-C", root, "rev-parse", "--path-format=absolute", "--git-common-dir"], capture_output=True, text=True)
    if r.returncode == 0:
        main = os.path.dirname(r.stdout.strip())
        if os.path.isdir(os.path.join(main, ".ucd")):
            return main
    return root


_libc = None


def clone_file(src, dst):
    global _libc
    if sys.platform == "darwin":
        if _libc is None:
            _libc = ctypes.CDLL(None, use_errno=True)
        if _libc.clonefile(os.fsencode(src), os.fsencode(dst), 0) == 0:
            return
    shutil.copy2(src, dst)


class Scratch:
    """A copy of the tree's tracked files, restored after every run."""

    def __init__(self, root, files, base, ucd):
        self.root = root
        self.dir = tempfile.mkdtemp(prefix="tree-", dir=base)
        self.state = {}
        for f in files:
            src = os.path.join(root, f)
            if os.path.islink(src) or not os.path.isfile(src):
                continue
            dst = os.path.join(self.dir, f)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            clone_file(src, dst)
        if ucd:
            os.symlink(ucd, os.path.join(self.dir, ".ucd"))
        self.state = self.snapshot()

    def snapshot(self):
        state = {}
        for d, dirs, names in os.walk(self.dir):
            dirs[:] = [x for x in dirs if x != "__pycache__" and not (d == self.dir and x in SKIP_DIRS)]
            for n in names:
                p = os.path.join(d, n)
                try:
                    st = os.lstat(p)
                except OSError:
                    continue
                state[os.path.relpath(p, self.dir)] = (st.st_mtime_ns, st.st_size)
        return state

    def written(self):
        """(written, removed): the files the run wrote or made, and those it removed"""
        now = self.snapshot()
        return (sorted(p for p, s in now.items() if self.state.get(p) != s),
                sorted(p for p in self.state if p not in now))

    def restore(self, paths):
        for p in paths:
            dst = os.path.join(self.dir, p)
            src = os.path.join(self.root, p)
            try:
                os.unlink(dst)
            except OSError:
                pass
            if p in self.state and os.path.isfile(src):
                clone_file(src, dst)
        self.state = self.snapshot()


def missing(gen, root, args):
    for n in gen.needs:
        if n == "lib":
            if not args.lib or not os.path.isfile(args.lib):
                return "the library built (--lib)"
        elif n.startswith(".ucd/"):
            if not os.path.exists(os.path.join(args.ucd_tree, n)):
                return os.path.join(args.ucd_tree, n)
        elif os.path.isabs(n):
            if not os.path.exists(n):
                return n
        elif shutil.which(n) is None:
            return n
    return None


def absent_tools(gen, root):
    """The tools of an entry missing from tools/: a defect of the tree, never a skip."""
    return ["tools/" + t for t in gen.tools if not os.path.isfile(os.path.join(root, "tools", t))]


def build_sanitizer(lib):
    """(SGCL_SANITIZER, cache): the sanitizer the CMake build of lib was configured
    with, read from the CMakeCache.txt of lib's directory or the nearest one above
    it; ("", None) where there is none or it names no sanitizer."""
    d = os.path.dirname(os.path.abspath(lib))
    while True:
        cache = os.path.join(d, "CMakeCache.txt")
        if os.path.isfile(cache):
            try:
                text = open(cache, encoding="utf-8", errors="replace").read()
            except OSError:
                return "", None
            m = re.search(r"(?m)^SGCL_SANITIZER:[A-Z]+=(.*)$", text)
            return (m.group(1).strip() if m else ""), cache
        up = os.path.dirname(d)
        if up == d:
            return "", None
        d = up


def sanitizer_flags(sanitizer, cxx):
    """The flags with which the build compiles and links its units under sanitizer
    (CMakeLists.txt): -fsanitize=, and for the address sanitizer under clang the
    real stack for locals. Empty without a sanitizer."""
    if not sanitizer:
        return ""
    flags = ["-fsanitize=" + sanitizer]
    if "address" in sanitizer.split(","):
        try:
            version = subprocess.run([cxx, "--version"], capture_output=True, text=True, timeout=60).stdout
        except (OSError, subprocess.SubprocessError):
            version = ""
        if "clang" in version:
            flags.append("-fsanitize-address-use-after-return=never")
    return " ".join(flags)


def expand(cmd, scratch, tmp, args):
    lib = ""
    if args.lib:
        parts = [shlex.quote(os.path.abspath(args.lib))]
        if args.lib.endswith((".dylib", ".so")):    # the shared build: found where it lies
            parts.append(shlex.quote("-Wl,-rpath," + os.path.dirname(os.path.abspath(args.lib))))
        system = ["-framework %s" % f for f in FRAMEWORKS] if sys.platform == "darwin" else ["-pthread"]
        lib = " ".join(parts + system)
    return (cmd.replace("{cxxflags}", args.cxx_flags)
               .replace("{sanitize}", args.sanitize)
               .replace("{cxx}", shlex.quote(args.cxx))
               .replace("{lib}", lib)
               .replace("{tmp}", shlex.quote(tmp))
               .replace("{root}", shlex.quote(scratch)))


def matches(path, patterns):
    return any(fnmatch.fnmatchcase(path, p) for p in patterns)


def show_diff(root, scratch, path, out):
    old_p = os.path.join(root, path)
    new_p = os.path.join(scratch, path)
    old = open(old_p, "rb").read() if os.path.isfile(old_p) else None
    new = open(new_p, "rb").read() if os.path.isfile(new_p) else b""
    if old is None:
        out.append("  %s: written by the run, not in the tree (%d bytes)" % (path, len(new)))
        return
    try:
        a = old.decode("utf-8").splitlines(keepends=True)
        b = new.decode("utf-8").splitlines(keepends=True)
    except UnicodeDecodeError:
        out.append("  %s: binary, %d bytes in the tree, %d written" % (path, len(old), len(new)))
        return
    lines = list(difflib.unified_diff(a, b, "tree/" + path, "run/" + path, n=1))
    for l in lines[:40]:
        out.append("    " + l.rstrip("\n"))
    if len(lines) > 40:
        out.append("    ... %d more lines of the diff" % (len(lines) - 40))


def contained(rows, text):
    """The lines of rows, each stripped, as consecutive stripped lines of text."""
    want = [l.strip() for l in rows.splitlines() if l.strip()]
    have = [l.strip() for l in text.splitlines()]
    if not want:
        return False
    for i in range(len(have) - len(want) + 1):
        if have[i:i + len(want)] == want:
            return True
    return False


def run_one(gen, scratch, args, base):
    """(status, lines): status 'ok', 'skip', 'diff' or 'error'."""
    out = []
    tmp = tempfile.mkdtemp(prefix=gen.name + "-", dir=base)
    env = dict(os.environ)
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    env.update(gen.env)
    # an output named whole is removed first: a generator that writes a file
    # only when it changed (tools/table_split.py) then writes it again
    for o in gen.outputs:
        if not any(c in o for c in "*?["):
            try:
                os.unlink(os.path.join(scratch.dir, o))
            except OSError:
                pass
    start = time.time()
    log = os.path.join(tmp, "run.log")
    status = "ok"
    with open(log, "wb") as lf:
        for cmd in gen.run:
            line = (expand(cmd, scratch.dir, tmp, args).replace("{python}", shlex.quote(gen.interpreter))
                    .replace("{icu}", shlex.quote(gen.icu_prefix)))
            left = gen.timeout - (time.time() - start)
            # a session of its own, so that a run past its time ends with
            # everything it started (go run's program, an oracle's children)
            p = subprocess.Popen(["/bin/sh", "-c", line], cwd=scratch.dir, env=env, stdout=lf, stderr=lf,
                                 stdin=subprocess.DEVNULL, start_new_session=True)
            try:
                code = p.wait(timeout=max(left, 1))
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(p.pid, signal.SIGKILL)
                except OSError:
                    pass
                p.wait()
                out.append("  did not end within %d s: %s" % (gen.timeout, line))
                status = "error"
                break
            if code:
                out.append("  failed (status %d): %s" % (code, line))
                status = "error"
                break
    if status == "error":
        tail = open(log, "rb").read().decode("utf-8", "replace").splitlines()[-15:]
        out += ["    | " + l for l in tail]
    written, removed = scratch.written()
    known = set()
    if status == "ok":
        for o in gen.outputs:
            if not any(c in o for c in "*?[") and o not in written:
                out.append("  did not write %s" % o)
                status = "error"
        for r in removed:
            if r in gen.outputs:
                continue
            out.append("  removed %s, which the tree has" % r)
            status = "error" if not matches(r, gen.outputs) else ("diff" if status == "ok" else status)
        for w in written:
            if not matches(w, gen.outputs):
                out.append("  wrote %s, which no output of the entry names" % w)
                status = "error"
            elif open(os.path.join(scratch.dir, w), "rb").read() != (
                    open(os.path.join(args.root, w), "rb").read() if os.path.isfile(os.path.join(args.root, w)) else None):
                if (gen.name, w) in KNOWN_DRIFT:
                    out.append("  %s: differs, known: %s" % (w, KNOWN_DRIFT[(gen.name, w)]))
                    known.add(w)
                    continue
                show_diff(args.root, scratch.dir, w, out)
                if status == "ok":
                    status = "diff"
        for (name, f) in sorted(KNOWN_DRIFT):
            if name == gen.name and f not in known and status != "error":
                out.append("  note: %s reproduces now: take it out of KNOWN_DRIFT" % f)
        for rows_name, tree_file in gen.contains:
            rows = open(os.path.join(tmp, rows_name), encoding="utf-8", errors="replace").read()
            text = open(os.path.join(args.root, tree_file), encoding="utf-8", errors="replace").read()
            if not contained(rows, text):
                out.append("  the %d lines it writes are not in %s" % (len(rows.splitlines()), tree_file))
                status = "diff"
    scratch.restore(written + removed)
    if not args.keep:
        shutil.rmtree(tmp, ignore_errors=True)
    if status == "ok" and known:
        status = "known"
    out.insert(0, "%s %s (%.0f s, %d files written)" % (
        {"ok": "ok   ", "known": "known", "diff": "DIFF ", "error": "ERROR"}[status], gen.name, time.time() - start, len(written)))
    return status, out


def check_listings(root, tool_files, tracked):
    """Every source of tools/ listed once; every generated file an output."""
    errors = []
    listed = {}
    for g in GENERATORS:
        for t in g.tools:
            listed.setdefault(t, set()).add("table")
    for t in SKIPPED:
        listed.setdefault(t, set()).add("SKIPPED")
    for t in NOT_GENERATORS:
        listed.setdefault(t, set()).add("NOT_GENERATORS")
    for f in tool_files:
        name = f[len("tools/"):]
        if "/" in name or not name.endswith(SOURCE_EXTENSIONS):
            continue
        where = listed.get(name, set())
        if not where:
            errors.append("tools/%s: not listed: a generator of the table, SKIPPED (with its reason) or NOT_GENERATORS" % name)
        elif len(where) > 1:
            errors.append("tools/%s: listed in %s" % (name, " and ".join(sorted(where))))
    names = {f[len("tools/"):] for f in tool_files}
    for t in sorted(listed):
        if t not in names:
            errors.append("tools/%s: listed but not in the tree" % t)
    outputs = [o for g in GENERATORS for o in g.outputs] + [c[1] for g in GENERATORS for c in g.contains]
    outputs += [o for _, outs in SKIPPED.values() for o in outs]
    for f in tracked:
        if not f.startswith(("sgcl/", "src/", "tests/", "benchmarks/")) or f.startswith("tests/tools/"):
            continue
        try:
            with open(os.path.join(root, f), "rb") as h:
                head = h.read(3000).decode("utf-8", "replace")
        except OSError:
            continue
        head = "\n".join(head.splitlines()[:30])
        claims = [m.group(4) for m in GENERATED_LINE.finditer(head)]
        if re.search(r"(?i)do not edit", head):
            claims += [m.group(5) for m in GENERATED_MARK.finditer(head)]
        for tool in claims:
            if tool not in NOT_GENERATORS and not matches(f, outputs) and f not in ORPHANS:
                errors.append("%s: says tools/%s generated it, and no entry writes it" % (f, tool))
                break
    entries = {g.name: g for g in GENERATORS}
    for (name, f) in sorted(KNOWN_DRIFT):
        if name not in entries or not matches(f, entries[name].outputs):
            errors.append("KNOWN_DRIFT names %s of %s, which is no output of an entry of that name" % (f, name))
    for f in sorted(ORPHANS):
        if f not in tracked:
            errors.append("%s: listed in ORPHANS but not in the tree" % f)
    return errors


def main():
    ap = argparse.ArgumentParser(description="run every deterministic generator of tools/ again and compare with the tree")
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--only", default="")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("-j", type=int, default=min(8, os.cpu_count() or 1))
    ap.add_argument("--cxx", default="clang++")
    ap.add_argument("--cxx-flags", default="")
    ap.add_argument("--lib", default="")
    ap.add_argument("--keep", default="")
    args = ap.parse_args()
    args.root = os.path.abspath(args.root)
    if args.j < 1:
        print("generators_check: -j takes a number of at least 1", file=sys.stderr)
        return 2
    tracked = git_files(args.root)
    if not tracked or not os.path.isdir(os.path.join(args.root, "tools")):
        print("generators_check: %s is no git tree with tools/" % args.root, file=sys.stderr)
        return 2
    names = [g.name for g in GENERATORS]
    if len(set(names)) != len(names):
        print("generators_check: two entries of one name", file=sys.stderr)
        return 2
    only = [n for n in args.only.split(",") if n]
    unknown = [n for n in only if n not in names]
    if unknown:
        print("generators_check: no entry %s (--list names them)" % ", ".join(unknown), file=sys.stderr)
        return 2
    if args.list:
        for g in GENERATORS:
            print("%-26s %s -> %s" % (g.name, " ".join("tools/" + t for t in g.tools), " ".join(g.outputs + [c[1] for c in g.contains])))
        for t, (why, _) in sorted(SKIPPED.items()):
            print("skipped  tools/%s: %s" % (t, why))
        for t, why in sorted(NOT_GENERATORS.items()):
            print("other    tools/%s: %s" % (t, why))
        for f, why in sorted(ORPHANS.items()):
            print("orphan   %s: %s" % (f, why))
        for (name, f), why in sorted(KNOWN_DRIFT.items()):
            print("known    %s %s: %s" % (name, f, why))
        return 0
    others = git_files(args.root, "--others", "--exclude-standard")
    tracked = sorted(set(tracked) | set(others or []))
    errors = check_listings(args.root, [f for f in tracked if f.startswith("tools/")], tracked)
    for e in errors:
        print("generators_check: error: " + e)
    args.ucd_tree = main_tree(args.root)
    # the sanitizer's flags of --cxx-flags (a build whose CMAKE_CXX_FLAGS
    # carries -fsanitize=undefined) and of SGCL_SANITIZER go to the programs
    # that link the library alone: an oracle is a reference built as it was
    # when its output was committed, and its own undefined behaviour is no
    # finding of the library (time_parse_oracle's date library overflows a
    # duration under -fsanitize=undefined)
    words = shlex.split(args.cxx_flags)
    given = [w for w in words if w.startswith(("-fsanitize", "-fno-sanitize"))]
    args.cxx_flags = " ".join(shlex.quote(w) for w in words if w not in given)
    sanitizer, cache = build_sanitizer(args.lib) if args.lib and os.path.isfile(args.lib) else ("", None)
    own = sanitizer_flags(sanitizer, args.cxx).split()
    args.sanitize = " ".join(shlex.quote(w) for w in given + [w for w in own if w not in given])
    if args.sanitize and args.lib and os.path.isfile(args.lib):
        print("generators_check: %s was built with a sanitizer (%s): the programs linking it are compiled with %s" % (
            args.lib, ", ".join((["SGCL_SANITIZER=%s of %s" % (sanitizer, cache)] if sanitizer else [])
                               + (["--cxx-flags"] if given else [])), args.sanitize))
    ucd = os.path.join(args.ucd_tree, ".ucd")
    chosen = [g for g in GENERATORS if not only or g.name in only]
    base = args.keep or tempfile.mkdtemp(prefix="generators_check-")
    if args.keep:
        os.makedirs(base, exist_ok=True)
    counts = {"ok": 0, "known": 0, "skip": 0, "diff": 0, "error": 0}
    runnable = []
    for g in chosen:
        gone = absent_tools(g, args.root)
        if gone:
            print("ERROR %s: %s not in the tree" % (g.name, ", ".join(gone)))
            counts["error"] += 1
            continue
        need = missing(g, args.root, args)
        if not need and g.python:
            interpreter, need = oracle_python(args.root, *g.python)
            if interpreter:
                g.interpreter = interpreter
        if not need and g.unicode:
            interpreter, need = unicode_python(args.root)
            if interpreter:
                g.interpreter = interpreter
        if not need and g.icu:
            prefix, need = icu_keg(args.root, g.icu)
            if prefix:
                g.icu_prefix = prefix
        why = ("needs " + need) if need else (g.guard(args.root) if g.guard else None)
        if why:
            print("skip  %s: %s" % (g.name, why))
            counts["skip"] += 1
        else:
            runnable.append(g)
    sys.stdout.flush()
    start = time.time()
    try:
        workers = max(1, min(args.j, len(runnable)))
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
            made = [pool.submit(Scratch, args.root, tracked, base, ucd if os.path.isdir(ucd) else None)
                    for _ in range(workers if runnable else 0)]
            free = [m.result() for m in made]
            pending = {}
            queue = list(runnable)
            while queue or pending:
                while queue and free:
                    g = queue.pop(0)
                    s = free.pop()
                    pending[pool.submit(run_one, g, s, args, base)] = s
                done, _ = concurrent.futures.wait(pending, return_when=concurrent.futures.FIRST_COMPLETED)
                for f in done:
                    free.append(pending.pop(f))
                    status, lines = f.result()
                    counts[status] += 1
                    print("\n".join(lines))
                    sys.stdout.flush()
    finally:
        if not args.keep:
            shutil.rmtree(base, ignore_errors=True)
    print("generators_check: %d entries in %.0f s: %d reproduced, %d with known differences only, %d skipped, %d differ, "
          "%d failed; %d listing errors; %d tools skipped as not deterministic, %d not generators" % (
              len(chosen), time.time() - start, counts["ok"], counts["known"], counts["skip"], counts["diff"], counts["error"],
              len(errors), len(SKIPPED), len(NOT_GENERATORS)))
    return 1 if counts["diff"] or counts["error"] or errors else 0


if __name__ == "__main__":
    sys.exit(main())
