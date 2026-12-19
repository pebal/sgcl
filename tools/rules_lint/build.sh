#!/bin/sh
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# Builds tools/rules_lint/rules_lint.cpp, the rules lint's clang tool (DESIGN 641), against an LLVM installation with
# LibTooling and libclang-cpp: Homebrew's (/opt/homebrew/opt/llvm) unless $LLVM names another prefix; with --plugin
# the same source as the compiler plugin of the agents' builds (DESIGN 751), a shared library that loads into the
# clang of that LLVM with -fplugin=. Either binary is kept in a cache directory under the hash of the source, of the
# plugin's baseline reader tools/rules_lint/baseline.h, of this script (its compile flags) and of the LLVM version, so
# a second call costs nothing and a change of any of them builds anew:
#
#   sh tools/rules_lint/build.sh [OUTPUT]             the tool
#   sh tools/rules_lint/build.sh --plugin [OUTPUT]    the plugin
#
# prints the path of the binary as its last line (OUTPUT, or $TMPDIR/sgcl-rules-lint/rules_lint-<hash>, the plugin
# $TMPDIR/sgcl-rules-lint/rules_lint_plugin-<hash>.dylib, .so elsewhere).
# Exits 77 with a message when the LLVM installation is absent (the ctest of the lint skips on it, the configure with
# SGCL_RULES_LINT_PLUGIN refuses with it), 1 when the build fails.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kind=tool
if [ "$1" = --plugin ]; then
    kind=plugin
    shift
fi
llvm=${LLVM:-/opt/homebrew/opt/llvm}
config="$llvm/bin/llvm-config"
if [ ! -x "$config" ] || [ ! -x "$llvm/bin/clang++" ] || [ ! -e "$llvm/lib/libclang-cpp.dylib" -a ! -e "$llvm/lib/libclang-cpp.so" ]; then
    echo "rules_lint: no LLVM with LibTooling and libclang-cpp at $llvm (brew install llvm, or LLVM=<prefix>)" >&2
    exit 77
fi
version=$("$config" --version)
hash=$( (cat "$here/rules_lint.cpp" "$here/baseline.h" "$here/build.sh"; echo "$version $llvm") | shasum | cut -c1-16)
root=$(cd "$here/../.." && pwd)  # the tree: tools/rules_lint/baseline.h is included by its path from the root
tmp=${TMPDIR:-/tmp}
if [ "$kind" = plugin ]; then
    case "$(uname -s)" in
        Darwin) ext=dylib; shared="-shared -undefined dynamic_lookup" ;;  # the symbols are the hosting clang's
        *) ext=so; shared="-shared -fPIC" ;;
    esac
    out=${1:-${tmp%/}/sgcl-rules-lint/rules_lint_plugin-$hash.$ext}
else
    out=${1:-${tmp%/}/sgcl-rules-lint/rules_lint-$hash}
fi
if [ -e "$out" ] && [ "$(cat "$out.hash" 2>/dev/null)" = "$hash" ]; then
    echo "$out"
    exit 0
fi
mkdir -p "$(dirname "$out")"
sdk=""
if command -v xcrun >/dev/null 2>&1; then
    sdk="-isysroot $(xcrun --show-sdk-path)"
fi
# LLVM is built without RTTI: the classes derived from its own (the visitor, the consumer) are too
# shellcheck disable=SC2046,SC2086
if [ "$kind" = plugin ]; then
    "$llvm/bin/clang++" $("$config" --cxxflags) -fno-rtti -O2 $sdk -I"$root" -DSGCL_RULES_LINT_PLUGIN $shared \
        "$here/rules_lint.cpp" -o "$out.tmp" || { rm -f "$out.tmp"; exit 1; }
else
    "$llvm/bin/clang++" $("$config" --cxxflags) -fno-rtti -O2 $sdk "$here/rules_lint.cpp" -o "$out.tmp" \
        $("$config" --ldflags) -lclang-cpp -lLLVM -Wl,-rpath,"$llvm/lib" || { rm -f "$out.tmp"; exit 1; }
fi
mv "$out.tmp" "$out"
echo "$hash" > "$out.hash"
echo "$out"
