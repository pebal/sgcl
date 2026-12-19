//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/grpc/detail/reflection.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/net/grpc/detail/reflection.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::grpc::detail {
    bool declares(const DescFile& f, std::string_view symbol) {
        std::string prefix(f.package.as_string_view());
        if (!prefix.empty()) {
            prefix += '.';
        }
        if (symbol.substr(0, prefix.size()) != prefix) {
            return false;
        }
        const std::string_view rest = symbol.substr(prefix.size());
        for (auto& e : f.enum_type) {
            if (e.name.as_string_view() == rest) {
                return true;
            }
        }
        for (auto& s : f.service) {
            if (s.name.as_string_view() == rest) {
                return true;
            }
            for (auto& m : s.method) {
                if (rest.size() == s.name.size() + 1 + m.name.size() && rest.substr(0, s.name.size()) == s.name.as_string_view() && rest[s.name.size()] == '.'
                    && rest.substr(s.name.size() + 1) == m.name.as_string_view()) {
                    return true;
                }
            }
        }
        // messages, by their dotted paths: a message is followed only where
        // rest begins with its path, and its nested messages by a loop over
        // the messages open, not a call a level (DESIGN 545, 1213); a frame
        // is a message and where its name stands in rest, no path copied
        struct Open {
            const DescMessage* message;   // f's: it lives for the call
            size_t at;                    // its name's place in rest
        };
        auto starts = [&](const string& name, size_t at) {
            return rest.size() - at >= name.size() && rest.compare(at, name.size(), name.as_string_view()) == 0;
        };
        sgcl::detail::SmallVector<Open, 8> open;
        for (auto& m : f.message_type) {
            if (starts(m.name, 0)) {
                open.push_back({&m, 0});
            }
        }
        while (!open.empty()) {
            const Open o = open[open.size() - 1];
            open.resize(open.size() - 1);
            const size_t end = o.at + o.message->name.size();
            if (end == rest.size()) {
                return true;
            }
            if (rest[end] != '.') {
                continue;
            }
            const std::string_view tail = rest.substr(end + 1);
            for (auto& e : o.message->enum_type) {
                if (e.name.as_string_view() == tail) {
                    return true;
                }
            }
            for (auto& n : o.message->nested_type) {
                if (n && starts(n->name, end + 1)) {
                    open.push_back({n.get(), end + 1});
                }
            }
        }
        return false;
    }
}
