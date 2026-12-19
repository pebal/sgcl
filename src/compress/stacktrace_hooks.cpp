//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress's zlib and zstd installed into core's stacktrace reader
// (src/core/stacktrace/object_file.h): an ELF compressed section's data
// (SHF_COMPRESSED, ELFCOMPRESS_ZLIB or ELFCOMPRESS_ZSTD). core is below
// compress (RULES §4 "Placement"), so the reader names no decoder; this
// object installs them when it is linked, and sgcl/compress/compress.h
// references it, so that a program that includes compress links it.
#include <sgcl/compress/limits.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/box.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/vector.h>
#include <src/core/stacktrace/object_file.h>

#include <cstdint>
#include <memory>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    namespace {
        namespace object = sgcl::detail::object;

        // A compressed section's bytes, held to the size the section's
        // header names (and the file's total by the reader); kept in the
        // library's vector, boxed, with no copy
        bool inflate_section(int kind, object::Bytes data, uint64_t size, object::OwnedSection& out) {
            if (size > object::MaxInflate || (kind != 1 && kind != 2)) {   // ELFCOMPRESS_ZLIB, ELFCOMPRESS_ZSTD
                return false;
            }
            const span<const byte> in(reinterpret_cast<const byte*>(data.data), data.size);
            limits l;
            l.max_size = size;
            auto r = kind == 1 ? zlib::decompress(in, l) : zstd::decompress(in, l);
            if (!r || r->size() != size) {
                return false;
            }
            using Kept = box<vector<byte>>;
            auto kept = std::make_unique<const Kept>(std::move(*r));
            out.data = reinterpret_cast<const uint8_t*>((*kept)->data());
            out.size = (*kept)->size();
            out.keep = object::OwnedSection::Keep(kept.release(), +[](const void* p) noexcept { delete static_cast<const Kept*>(p); });
            return true;
        }

        const bool installed = [] {
            object::set_section_decompress(&inflate_section);
            return true;
        }();
    }

    // declared SGCL_API in sgcl/compress/compress.h, which this unit does not
    // include (the umbrella of the module): the attribute is given here too,
    // or the definition is hidden in the shared library and the header's
    // inline stacktrace_hooks_linked does not link in a program of it
    SGCL_API bool stacktrace_hooks() noexcept {
        return installed;
    }
}
