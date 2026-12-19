//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/ingress_string.h: per message and per
// chunk, not per byte (DESIGN 572: compile time)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/ingress_string.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::detail {

    void IngressString::begin(size_t declared, size_t arrived) {
        _reserve = IngressReserve{.declared = declared, .arrived = arrived};
        _have = 0;
        _room = StringAccess::unfilled<string>(_fit(_reserve.initial()));
    }

    void IngressString::append(const char* p, size_t n) {
        n = std::min(n, missing());
        while (n) {
            if (_have == _room.bound) {
                _grow();
            }
            const size_t k = std::min(n, _room.bound - _have);
            copy_bytes(_room.chars + _have, p, k);
            _have += k;
            p += k;
            n -= k;
        }
    }

    char* IngressString::room(size_t& n) {
        if (_have == _room.bound && missing()) {
            _grow();
        }
        n = std::min(_room.bound - _have, missing());
        return _room.chars + _have;
    }

    string IngressString::finish() noexcept {
        string s = StringAccess::finish(std::move(_room), _have);
        reset();
        return s;
    }

    void IngressString::reset() noexcept {
        _room = StringAccess::Unfilled<string>();
        _have = 0;
        _reserve = IngressReserve();
    }

    size_t IngressString::_fit(size_t asked) const noexcept {
        const size_t declared = size_t(_reserve.declared);
        constexpr size_t Page = config::page_size;
        if (asked >= declared || asked + Over <= Page) {
            return asked;
        }
        const size_t bytes = asked + Over;
        size_t pages = (bytes + Page - 1) / Page;   // 2 at least
        if (bytes - (pages - 1) * Page <= Page / 8) {
            --pages;
        }
        if (declared + Over <= (pages + 1) * Page) {
            return declared;
        }
        return std::max(pages * Page - Over, _have + 1);
    }

    void IngressString::_grow() {
        StringAccess::Unfilled<string> bigger = StringAccess::unfilled<string>(_fit(_reserve.next(_have)));
        if (_have) {
            copy_bytes(bigger.chars, _room.chars, _have);
        }
        _room = std::move(bigger);   // the old room given back now
    }
}
