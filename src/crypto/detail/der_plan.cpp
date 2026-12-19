//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/crypto/detail/der_plan.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/vector.h>

#include <cassert>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    namespace {
        // A one-byte tag and DER's length of n: the short form under 0x80,
        // else 0x80 + the count of its bytes and the bytes, the high first
        unsigned char* der_put_header(unsigned char* o, uint8_t tag, size_t n) noexcept {
            *o++ = tag;
            if (n < 0x80) {
                *o++ = static_cast<unsigned char>(n);
                return o;
            }
            unsigned k = 0;
            for (size_t v = n; v != 0; v >>= 8) {
                ++k;
            }
            *o++ = static_cast<unsigned char>(0x80 | k);
            for (unsigned i = k; i-- > 0;) {
                *o++ = static_cast<unsigned char>(n >> (8 * i));
            }
            return o;
        }
    }

    void DerPlan::element(span<const byte> der) {
        _parts.push_back(Part{der.data(), der.size(), 0, 0, 0, Kind::element});
        _measured = false;
    }

    void DerPlan::primitive(uint8_t tag, span<const byte> content) {
        _parts.push_back(Part{content.data(), content.size(), 0, 0, tag, Kind::primitive});
        _measured = false;
    }

    size_t DerPlan::room(uint8_t tag, size_t n) {
        _parts.push_back(Part{nullptr, n, 0, 0, tag, Kind::room});
        _measured = false;
        return _parts.size() - 1;
    }

    void DerPlan::open(uint8_t tag) {
        _open.push_back(_parts.size());
        _parts.push_back(Part{nullptr, 0, 0, 0, tag, Kind::constructed});
        _measured = false;
    }

    void DerPlan::close() {
        assert(!_open.empty() && "DerPlan: close() without open()");
        _parts[_open.back()].end = _parts.size();
        _open.pop_back();
        _measured = false;
    }

    size_t DerPlan::_whole(const Part& p) const noexcept {
        return p.kind == Kind::element ? p.length : der_header_size(p.length) + p.length;
    }

    // From the last part to the first: a constructed element's parts come
    // after it, so their lengths are known when it is reached. Its content
    // is its direct parts, each skipping over the parts inside it
    void DerPlan::_measure() noexcept {
        for (size_t i = _parts.size(); i-- > 0;) {
            Part& p = _parts[i];
            if (p.kind != Kind::constructed) {
                continue;
            }
            size_t n = 0;
            for (size_t j = i + 1; j < p.end; j = _parts[j].kind == Kind::constructed ? _parts[j].end : j + 1) {
                n += _whole(_parts[j]);
            }
            p.length = n;
        }
        _measured = true;
    }

    size_t DerPlan::size() {
        assert(_open.empty() && "DerPlan: an open() not closed");
        if (!_measured) {
            _measure();
        }
        size_t n = 0;
        for (size_t j = 0; j < _parts.size(); j = _parts[j].kind == Kind::constructed ? _parts[j].end : j + 1) {
            n += _whole(_parts[j]);
        }
        return n;
    }

    // In the parts' order, which is DER's: a constructed element's header,
    // then its parts
    vector<byte> DerPlan::write() {
        const size_t n = size();
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, n);
        unsigned char* const base = reinterpret_cast<unsigned char*>(out.data());
        unsigned char* o = base;
        for (Part& p : _parts) {
            switch (p.kind) {
                case Kind::element:
                    sgcl::detail::copy_bytes(o, p.data, p.length);
                    o += p.length;
                    break;
                case Kind::primitive:
                    o = der_put_header(o, p.tag, p.length);
                    sgcl::detail::copy_bytes(o, p.data, p.length);
                    o += p.length;
                    break;
                case Kind::room:
                    o = der_put_header(o, p.tag, p.length);
                    p.at = size_t(o - base);
                    o += p.length;
                    break;
                case Kind::constructed:
                    o = der_put_header(o, p.tag, p.length);
                    break;
            }
        }
        assert(size_t(o - base) == n);
        return out;
    }
}
