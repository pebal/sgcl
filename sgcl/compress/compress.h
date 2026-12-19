//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

// The compress module: DEFLATE and its wrappings (flate, zlib, gzip),
// bzip2, LZW, LZMA and xz, LZ4, Snappy, zstd, brotli, and the zip, tar and 7z archives;
// the families of its classes (family.h, mixin/)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/compress/tar.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
// IWYU pragma: end_exports

// OpenPGP's compressed messages (crypto::openpgp) are decoded by compress,
// which is above crypto: a program that includes compress links its
// decoders into the OpenPGP reader (src/compress/openpgp_hooks.cpp)
namespace sgcl::inline v1::compress::detail {
    SGCL_API bool openpgp_hooks() noexcept;

    inline const bool openpgp_hooks_linked = openpgp_hooks();

    // The file and line of a stacktrace from an ELF's compressed debug
    // sections are read through compress's zlib and zstd, which core's
    // reader cannot name: a program that includes compress links them into
    // it (src/compress/stacktrace_hooks.cpp)
    SGCL_API bool stacktrace_hooks() noexcept;

    inline const bool stacktrace_hooks_linked = stacktrace_hooks();
}
