//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): DER written in one pass into
// one buffer, every length found before the first byte is written (CMS and
// S/MIME, crypto/cms.h, crypto/smime.h).
//
// encoding::asn1's builders copy their children into a new element at every
// level, so a content inside five levels of SEQUENCE and tag was copied
// five times, and once more into the vector handed back (a memory survey of
// 2026-10-11, K1: 7-8 bytes a content byte). A plan instead lists the parts
// in their order: whole elements already encoded (an algorithm identifier,
// the recipients), a content given as a view, room for a content the caller
// writes after (a ciphertext sealed in place), and the constructed elements
// around them. size() adds the lengths up from the inside out, write() puts
// each header and each part once into a buffer of exactly that size. What
// the plan holds is a few words a part; the parts' bytes are the caller's
// and must live until write().
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::crypto::detail {
    class DerPlan {
    public:
        // An element already in DER (an asn1's bytes(), a certificate's
        // raw()), written as it is
        SGCL_API void element(span<const byte> der);

        // A primitive element of the tag (its one byte: 0x04 an OCTET
        // STRING, 0x80 a [0] IMPLICIT one) over the content
        SGCL_API void primitive(uint8_t tag, span<const byte> content);

        // A primitive element of the tag whose n bytes of content the
        // caller writes after write(), at content_at() of the number this
        // returns
        SGCL_API size_t room(uint8_t tag, size_t n);

        // A constructed element of the tag (0x30, 0x31, 0xA0): the parts
        // added up to its close() are its content
        SGCL_API void open(uint8_t tag);
        SGCL_API void close();

        // The bytes of the whole; every open() closed
        SGCL_API size_t size();

        // The whole, size() bytes, in a vector of exactly that size (the
        // rooms' bytes not written)
        SGCL_API vector<byte> write();

        // Where the content of the room numbered `room` lies in what write()
        // wrote
        size_t content_at(size_t room) const noexcept {
            return _parts[room].at;
        }

    private:
        enum class Kind : uint8_t {
            element,
            primitive,
            room,
            constructed
        };

        struct Part {
            const byte* data = nullptr;
            size_t length = 0;      // the content's (an element's: the whole of it)
            size_t end = 0;         // constructed: the index past its last part
            size_t at = 0;          // where its content was written
            uint8_t tag = 0;
            Kind kind = Kind::element;
        };

        std::vector<Part> _parts;
        std::vector<size_t> _open;   // the constructed elements not closed yet
        bool _measured = false;

        // The bytes the part takes, its header with its content
        size_t _whole(const Part& p) const noexcept;

        void _measure() noexcept;
    };

    // The bytes DER's header of a one-byte tag and a content of n bytes takes
    constexpr size_t der_header_size(size_t n) noexcept {
        size_t s = 2;
        if (n >= 0x80) {
            for (size_t v = n; v != 0; v >>= 8) {
                ++s;
            }
        }
        return s;
    }
}
