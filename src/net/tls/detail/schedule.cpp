//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/schedule.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <src/net/tls/detail/schedule.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::tls::detail {
    const char*& label_prefix() noexcept {
        static thread_local const char* prefix = "tls13 ";
        return prefix;
    }

    bool export13(Hash h, const Secret& exporter_master, const char* label, span<const byte> context, span<byte> out) noexcept {
        uint8_t empty[MaxHashSize];
        empty_hash(h, empty);
        Secret s;   // Derive-Secret(exporter_master, label, ""), its size the hash's
        s.size = uint8_t(hash_size(h));
        if (!expand_label(h, room_of(s.bytes, s.size), exporter_master.view(), label, bytes_of(empty, hash_size(h)))) {
            return false;
        }
        Transcript t(h);
        t.update(context);
        uint8_t ch[MaxHashSize];
        t.value_to(ch);
        return expand_label(h, out, s.view(), "exporter", bytes_of(ch, hash_size(h)));
    }

    bool export_arguments(string_view label, size_t context_size, size_t length, size_t hash_length) noexcept {
        if (label.size() > MaxLabel || length == 0 || length > 255 * hash_length || context_size > 0xFFFF) {
            return false;
        }
        return label.find('\0') == string_view::npos;   // the label's characters: no secret, and 249 at most
    }
}
