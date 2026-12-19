//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/blocklist.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/string.h>
#include <sgcl/net/ip.h>
#include <sgcl/txt/idna.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/blocklist.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    int64_t BlocklistData::find(const uint8_t* lower, size_t size, uint64_t h) const noexcept {
        if (slots.empty()) {
            return -1;
        }
        size_t mask = slots.size() - 1;
        for (size_t i = size_t(h) & mask;; i = (i + 1) & mask) {
            uint32_t s = slots[i];
            if (s == 0) {
                return -1;
            }
            const Entry& e = entries[s - 1];
            if (e.hash == h && e.name_size == size && std::memcmp(names.data() + e.name_at, lower, size) == 0) {
                return int64_t(s - 1);
            }
        }
    }

    void BlocklistData::grow() {
        size_t cap = slots.empty() ? 16 : slots.size() * 2;
        slots.assign(cap, 0);
        for (size_t k = 0; k < entries.size(); ++k) {
            for (size_t i = size_t(entries[k].hash) & (cap - 1);; i = (i + 1) & (cap - 1)) {
                if (slots[i] == 0) {
                    slots[i] = uint32_t(k + 1);
                    break;
                }
            }
        }
    }

    constinit uint64_t blocklist_arena_max = UINT32_MAX;

    bool BlocklistData::add(const DnsName& lower, uint8_t kind, std::string_view text, BlocklistLine& line) {
        uint64_t h = hash_bytes(lower.bytes, lower.size);
        int64_t k = find(lower.bytes, lower.size, h);
        const int group = kind & (block_kind::allow_exact | block_kind::allow_subtree) ? 2 : (kind == block_kind::exact ? 1 : 0);
        // the arenas' bounds, checked where they grow: a new name, the
        // line's first entry that keeps its text (offsets of 32 bits)
        const bool keeps = !line.kept && (k < 0 || entries[size_t(k)].text_size[group] == 0);
        if ((k < 0 && (names.size() + lower.size > blocklist_arena_max || entries.size() + 1 >= UINT32_MAX)) ||
            (keeps && texts.size() + text.size() > blocklist_arena_max)) [[unlikely]] {
            return false;
        }
        if (k < 0) {
            if ((entries.size() + 1) * 2 > slots.size()) {
                grow();
            }
            Entry e;
            e.hash = h;
            e.name_at = uint32_t(names.size());
            e.name_size = lower.size;
            names.insert(names.end(), lower.bytes, lower.bytes + lower.size);
            entries.push_back(e);
            k = int64_t(entries.size() - 1);
            size_t cap = slots.size();
            for (size_t i = size_t(h) & (cap - 1);; i = (i + 1) & (cap - 1)) {
                if (slots[i] == 0) {
                    slots[i] = uint32_t(k + 1);
                    break;
                }
            }
        }
        Entry& e = entries[size_t(k)];
        if (!(e.kinds & kind)) {
            if (kind & (block_kind::allow_exact | block_kind::allow_subtree)) {
                ++exceptions;
            } else {
                ++blocks;
            }
        }
        e.kinds = uint8_t(e.kinds | kind);
        if (e.text_size[group] == 0) {
            if (!line.kept) {
                line.at = uint32_t(texts.size());
                line.kept = true;
                texts.insert(texts.end(), text.data(), text.data() + text.size());
            }
            e.text_at[group] = line.at;
            e.text_size[group] = uint32_t(text.size());
        }
        return true;
    }

    int64_t BlocklistData::lookup(const DnsName& lower, std::string_view* line) const noexcept {
        if (entries.empty()) {
            return -1;
        }
        int64_t blocked = -1;
        int group = 0;
        size_t at = 0;
        for (bool self = true;; self = false) {
            const uint8_t* p = lower.bytes + at;
            size_t size = lower.size - at;
            int64_t k = find(p, size, hash_bytes(p, size));
            if (k >= 0) {
                const Entry& e = entries[size_t(k)];
                if ((e.kinds & block_kind::allow_subtree) || (self && (e.kinds & block_kind::allow_exact))) {
                    return -1;   // an exception wins over every block entry
                }
                if (blocked < 0) {
                    if (self && (e.kinds & block_kind::exact)) {
                        blocked = k;
                        group = 1;
                    } else if (self && (e.kinds & block_kind::subtree)) {
                        blocked = k;
                        group = 0;
                    } else if (!self && (e.kinds & (block_kind::subtree | block_kind::under))) {
                        blocked = k;
                        group = 0;
                    }
                }
            }
            if (lower.bytes[at] == 0) {
                break;
            }
            at += size_t(lower.bytes[at]) + 1;
        }
        if (blocked >= 0 && line) {
            const Entry& e = entries[size_t(blocked)];
            *line = std::string_view(texts.data() + e.text_at[group], e.text_size[group]);
        }
        return blocked;
    }

    bool block_name(std::string_view text, DnsName& out) {
        std::string converted;   // a name of Unicode as IDNA's ASCII, read again as the name (once: what to_ascii gives is ASCII)
        for (;;) {
            if (text.empty() || text == "." || text.size() > DnsMaxNameText) {
                return false;
            }
            bool ascii = true;
            for (char c : text) {
                unsigned char u = static_cast<unsigned char>(c);
                if (u >= 0x80) {
                    ascii = false;
                } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
                    return false;
                }
            }
            if (ascii) {
                break;
            }
            if (!converted.empty()) {
                return false;
            }
            auto a = sgcl::txt::idna::to_ascii(string(text), sgcl::txt::idna::options::whatwg());
            if (!a || a->empty()) {
                return false;
            }
            converted.assign(a->as_string_view());
            text = converted;
        }
        if (!dns_name_from_text(text, out)) {
            return false;
        }
        dns_name_lower(out);
        return true;
    }

    bool block_line(std::string_view line, BlocklistData& d) {
        auto trim = [](std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
                s.remove_prefix(1);
            }
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
                s.remove_suffix(1);
            }
            return s;
        };
        std::string_view s = trim(line);
        if (s.empty() || s[0] == '#' || s[0] == '!' || (s.front() == '[' && s.back() == ']')) {
            return true;   // a comment, a header: nothing, and no fault
        }
        const std::string_view written = s;
        BlocklistLine kept;   // the line kept once, by its first entry, whatever the number of its names
        if (auto hash = s.find(" #"); hash != std::string_view::npos) {
            s = trim(s.substr(0, hash));
        } else if (auto tab = s.find("\t#"); tab != std::string_view::npos) {
            s = trim(s.substr(0, tab));
        }
        DnsName name;
        if (s.size() > 4 && s.substr(0, 4) == "@@||") {
            std::string_view n = s.substr(4);
            if (n.ends_with("^|")) {
                n.remove_suffix(2);
            } else if (n.ends_with("^")) {
                n.remove_suffix(1);
            } else {
                return false;
            }
            if (!block_name(n, name)) {
                return false;
            }
            return d.add(name, block_kind::allow_subtree, written, kept);
        }
        if (s.size() > 2 && s.substr(0, 2) == "@@") {
            if (!block_name(s.substr(2), name)) {
                return false;
            }
            return d.add(name, block_kind::allow_exact, written, kept);
        }
        if (s.size() > 2 && s.substr(0, 2) == "||") {
            std::string_view n = s.substr(2);
            if (n.ends_with("^|")) {
                n.remove_suffix(2);
            } else if (n.ends_with("^")) {
                n.remove_suffix(1);
            } else {
                return false;   // a modifier ($important, $client...) or a path: not a DNS rule
            }
            if (!block_name(n, name)) {
                return false;
            }
            return d.add(name, block_kind::subtree, written, kept);
        }
        if (s.size() > 2 && s.substr(0, 2) == "*.") {
            if (!block_name(s.substr(2), name)) {
                return false;
            }
            return d.add(name, block_kind::under, written, kept);
        }
        // a hosts line: an address, then names
        size_t space = s.find_first_of(" \t");
        if (space != std::string_view::npos) {
            std::string_view first = s.substr(0, space);
            uint8_t b[16];
            if (!IpText::parse_v4(first, b) && !IpText::parse_v6(first, b)) {
                return false;
            }
            std::string_view rest = trim(s.substr(space));
            bool any = false;
            while (!rest.empty()) {
                size_t end = rest.find_first_of(" \t");
                std::string_view n = rest.substr(0, end);
                if (!block_preamble(n)) {
                    if (!block_name(n, name)) {
                        return false;
                    }
                    if (!d.add(name, block_kind::exact, written, kept)) {
                        return false;
                    }
                }
                any = true;
                rest = end == std::string_view::npos ? std::string_view() : trim(rest.substr(end));
            }
            return any;
        }
        if (block_preamble(s)) {
            return true;
        }
        if (!block_name(s, name)) {
            return false;
        }
        return d.add(name, block_kind::exact, written, kept);
    }

    void block_text(std::string_view text, BlocklistData& d) {
        size_t i = 0;
        while (i < text.size()) {
            size_t end = text.find('\n', i);
            std::string_view line = text.substr(i, end == std::string_view::npos ? std::string_view::npos : end - i);
            if (!block_line(line, d)) {
                ++d.invalid;
            }
            if (end == std::string_view::npos) {
                break;
            }
            i = end + 1;
        }
    }
}
