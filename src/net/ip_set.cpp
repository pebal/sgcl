//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ip_set.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/ip_set.h>
#include <sgcl/core/detail/bytes.h>
#include <bit>
#include <cassert>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace sgcl::inline v1::net {
    namespace detail {
        ip_network network_of(const array<uint8_t, 16>& b, int32_t root, int depth) {
            if (root == 0) {
                return ip_network(ip_address::v4(b[12], b[13], b[14], b[15]), depth);
            }
            return ip_network(ip_address::v6(b), depth);
        }

        namespace {
            // Whether two subtrees hold the same networks: their shapes the
            // same, node by node, nothing made. A set is kept in its
            // fewest networks (add merges two halves held into their
            // parent and drops what a node held has under it; remove
            // splits a node held into its halves and gives back the nodes
            // left with nothing under them; ::ffff:0:0/96, IPv4's, counted
            // either way in the IPv6 trie: mapped_parent), so the same
            // addresses are one shape (what networks() lists of it is the
            // same list). The
            // left child followed in the loop, the right one recursed: at
            // most 128 frames, the address's bits
            bool same_shape(const IpTrie& x, int32_t a, const IpTrie& y, int32_t b) noexcept {
                for (;;) {
                    const auto& p = x.at(a);
                    const auto& q = y.at(b);
                    if ((p.slot >= 0) != (q.slot >= 0) || (p.child[0] >= 0) != (q.child[0] >= 0) || (p.child[1] >= 0) != (q.child[1] >= 0)) {
                        return false;
                    }
                    // rules-lint: ok 128 levels: a node lies at its prefix's bit, at most the 128 of an address, whatever the networks added
                    if (p.child[1] >= 0 && p.child[0] >= 0 && !same_shape(x, p.child[1], y, q.child[1])) {
                        return false;
                    }
                    const int k = p.child[0] >= 0 ? 0 : 1;
                    if (p.child[k] < 0) {
                        return true;
                    }
                    a = p.child[k];
                    b = q.child[k];
                }
            }

            // Whether the node at `depth` of the path b in the trie `root` is
            // ::fffe:0:0/95, whose right half ::ffff:0:0/96 is IPv4's
            // 0.0.0.0/0 (IpTrie::net_key sends every network of 96 bits or
            // more there to the IPv4 trie): the IPv6 trie holds no node at
            // or inside it, which no lookup would reach while the walks
            // listed it, and counts it as neither held nor free: add merges
            // the /95 when its left half is held, remove splits it into
            // that half alone
            bool mapped_parent(const array<uint8_t, 16>& b, int32_t root, int depth) noexcept {
                if (root != 1 || depth != 95) {
                    return false;
                }
                for (size_t i = 0; i < 10; ++i) {
                    if (b[i] != 0) {
                        return false;
                    }
                }
                return b[10] == 0xff && (b[11] & 0xfe) == 0xfe;
            }

            constexpr size_t decimal_size(unsigned v) noexcept {
                return v >= 100 ? 3 : v >= 10 ? 2 : 1;
            }

            // The length of what ip_network::write_text writes for the
            // network of a path (ip.cpp's IpText: dotted decimal; RFC 5952,
            // the longest run of two zero groups or more as "::", the first
            // of equal ones, "::ffff:" and dotted decimal for an
            // IPv4-mapped address), counted without the network made or
            // its text written
            size_t text_size(const array<uint8_t, 16>& b, int32_t root, int depth) noexcept {
                size_t n = 1 + decimal_size(unsigned(depth));   // "/" and the bits
                auto v4 = [&](size_t at) {
                    return 3 + decimal_size(b[at]) + decimal_size(b[at + 1]) + decimal_size(b[at + 2]) + decimal_size(b[at + 3]);
                };
                if (root == 0) {
                    return n + v4(12);
                }
                bool mapped = b[10] == 0xff && b[11] == 0xff;
                for (size_t i = 0; i < 10 && mapped; ++i) {
                    mapped = b[i] == 0;
                }
                if (mapped) {
                    return n + 7 + v4(12);
                }
                unsigned groups[8];
                for (int g = 0; g < 8; ++g) {
                    groups[g] = (unsigned(b[size_t(2 * g)]) << 8) | b[size_t(2 * g + 1)];
                }
                int best = -1, best_len = 1;
                for (int g = 0; g < 8;) {
                    if (groups[g] != 0) {
                        ++g;
                        continue;
                    }
                    const int start = g;
                    while (g < 8 && groups[g] == 0) {
                        ++g;
                    }
                    if (g - start > best_len) {
                        best = start;
                        best_len = g - start;
                    }
                }
                for (int g = 0; g < 8; ++g) {
                    if (best >= 0 && g >= best && g < best + best_len) {
                        continue;
                    }
                    n += groups[g] ? size_t(std::bit_width(groups[g]) + 3) / 4 : 1;
                }
                if (best < 0) {
                    return n + 7;
                }
                const int before = best, after = 8 - best - best_len;
                return n + 2 + size_t(before > 0 ? before - 1 : 0) + size_t(after > 0 ? after - 1 : 0);
            }

            // The network of a path as ip_network::write_text writes it
            // (the address by ip.cpp's IpText, "/" and the bits), after ", "
            // unless it is the first (at == start): into [at, end), never
            // past the room counted for it (text_size); at moved past it
            void write_path(const array<uint8_t, 16>& b, int32_t root, int depth, char*& at, const char* start, const char* end) noexcept {
                char buf[2 + ip_network::MaxText];
                char* p = buf;
                if (at != start) {
                    *p++ = ',';
                    *p++ = ' ';
                }
                p += root == 0 ? IpText::write_v4(b.data() + 12, p) : IpText::write_v6(ip_address::v6(b), p);
                *p++ = '/';
                const unsigned d = unsigned(depth);
                if (d >= 100) {
                    *p++ = char('0' + d / 100);
                }
                if (d >= 10) {
                    *p++ = char('0' + d / 10 % 10);
                }
                *p++ = char('0' + d % 10);
                const size_t k = size_t(p - buf);
                if (size_t(end - at) < k) {
                    assert(!"ip_set::to_string: a text longer than counted");
                    return;
                }
                sgcl::detail::copy_bytes(at, buf, k);
                at += k;
            }

            // Every node with a slot under `node`, in the order of
            // each_slot (the node, then its left subtree, then its right
            // one), f(path, depth) with the path's bits from the family's
            // first bit (`from`) as 16 bytes, the rest zero. The bits go
            // down by value in two words, so nothing is undone on the way
            // back; a chain of one child is followed in the loop and only a
            // node with two children recurses (into the left one): at most
            // 128 frames, the address's bits, and a call per branch, not
            // per node (each_slot's call and bit undone per node made the
            // two walks most of to_string's time)
            template<class F>
            void walk_slots(const IpTrie& t, int32_t node, int depth, int from, uint64_t hi, uint64_t lo, F& f) {
                for (;;) {
                    const auto& x = t.at(node);
                    if (x.slot >= 0) {
                        array<uint8_t, 16> b;
                        for (int k = 0; k < 8; ++k) {
                            b[size_t(k)] = uint8_t(hi >> (56 - 8 * k));
                            b[size_t(8 + k)] = uint8_t(lo >> (56 - 8 * k));
                        }
                        f(b, depth);
                    }
                    const int32_t left = x.child[0], right = x.child[1];
                    if (right < 0) {
                        if (left < 0) {
                            return;
                        }
                        node = left;
                    } else {
                        if (left >= 0) {
                            // rules-lint: ok 128 levels: a node lies at its prefix's bit, at most the 128 of an address, whatever the networks added
                            walk_slots(t, left, depth + 1, from, hi, lo, f);
                        }
                        const int i = from + depth;   // the bit of this level, 0 the first of the 128
                        if (i < 64) {
                            hi |= uint64_t(1) << (63 - i);
                        } else {
                            lo |= uint64_t(1) << (127 - i);
                        }
                        node = right;
                    }
                    ++depth;
                }
            }
        }
    }

    expected<ip_set, io::error> ip_set::parse(string_view text) noexcept {
        ip_set s;
        std::string_view v = text;
        size_t i = 0;
        while (i < v.size()) {
            while (i < v.size() && (v[i] == ',' || v[i] == ' ' || v[i] == '\t' || v[i] == '\n' || v[i] == '\r')) {
                ++i;
            }
            size_t j = i;
            while (j < v.size() && v[j] != ',' && v[j] != ' ' && v[j] != '\t' && v[j] != '\n' && v[j] != '\r') {
                ++j;
            }
            if (j > i) {
                const std::string_view word = v.substr(i, j - i);   // read where it lies: a string only for the error
                if (word.find('/') != std::string_view::npos) {
                    auto n = ip_network::parse(word);
                    if (!n) {
                        return unexpected(detail::net_error(errc::invalid_address, "parse IP set", string(word)));
                    }
                    s.add(*n);
                } else {
                    auto a = ip_address::parse(word);
                    if (!a) {
                        return unexpected(detail::net_error(errc::invalid_address, "parse IP set", string(word)));
                    }
                    s.add(*a);
                }
            }
            i = j;
        }
        return s;
    }

    bool ip_set::overlaps(const ip_network& n) const noexcept {
        int32_t at;
        int bits;
        int r = _walk(n, at, bits);
        if (r != 0) {
            return r == 1;
        }
        const auto& node = _t.at(at);
        return node.child[0] >= 0 || node.child[1] >= 0;   // a node is kept only over a network held
    }

    int ip_set::_walk(const ip_network& n, int32_t& at, int& bits) const noexcept {
        array<uint8_t, 16> b;
        int from;
        if (!detail::IpTrie::net_key(n, b, at, bits, from)) {
            return -1;
        }
        for (int d = 0;; ++d) {
            const auto& node = _t.at(at);
            if (node.slot >= 0) {
                return 1;
            }
            if (d == bits) {
                return 0;
            }
            at = node.child[detail::IpTrie::bit(b, from + d)];
            if (at < 0) {
                return -1;
            }
        }
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        int32_t IpTrie::make() {
            if (!_free.empty()) {
                int32_t n = _free.back();
                _free.pop_back();
                _nodes[size_t(n)] = Node();
                return n;
            }
            _nodes.push_back(Node());
            return int32_t(_nodes.size() - 1);
        }

        void IpTrie::drop_children(int32_t n) {
            for (int k = 0; k < 2; ++k) {
                int32_t c = _nodes[size_t(n)].child[k];
                if (c >= 0) {
                    // rules-lint: ok 128 levels: a node lies at its prefix's bit, at most the 128 of an address, whatever the networks added
                    drop_children(c);
                    _free.push_back(c);
                    _nodes[size_t(n)].child[k] = -1;
                }
            }
        }

        void IpTrie::free_node(int32_t n) {
            drop_children(n);
            _free.push_back(n);
        }

        void IpTrie::clear() {
            _nodes.clear();
            _free.clear();
            _nodes.resize(2);
        }
    }

    ip_set::ip_set(std::initializer_list<ip_network> networks) {
        for (auto& n : networks) {
            add(n);
        }
    }

    ip_set::ip_set(const vector<ip_network>& networks) {
        for (auto& n : networks) {
            add(n);
        }
    }

    ip_set::ip_set(string_view text)
    : ip_set(parse(text).value()) {
    }

    void ip_set::add(const ip_network& n) {
        array<uint8_t, 16> b;
        int32_t root;
        int bits, from;
        if (!detail::IpTrie::net_key(n, b, root, bits, from)) {
            return;
        }
        std::vector<int32_t> path = {root};
        int32_t at = root;
        for (int d = 0; d < bits; ++d) {
            if (_t.at(at).slot >= 0) {
                return;   // within a network held already
            }
            const int k = detail::IpTrie::bit(b, from + d);
            int32_t c = _t.at(at).child[k];
            if (c < 0) {
                c = _t.make();
                _t.at(at).child[k] = c;
            }
            at = c;
            path.push_back(at);
        }
        _t.at(at).slot = 1;
        _t.drop_children(at);
        // two halves both in are their parent; ::fffe:0:0/95's right half,
        // ::ffff:0:0/96, is IPv4's and counts as neither in nor out here
        // (mapped_parent): its left half in is the whole /95. So the IPv6
        // trie stays in its fewest networks with that /96 counted either
        // way, and the same addresses are the same shape (same_shape)
        for (size_t i = path.size() - 1; i > 0; --i) {
            auto& parent = _t.at(path[i - 1]);
            const int32_t l = parent.child[0], r = parent.child[1];
            const bool right = r >= 0 ? _t.at(r).slot >= 0 : detail::mapped_parent(b, root, int(i - 1));
            if (l < 0 || _t.at(l).slot < 0 || !right) {
                break;
            }
            parent.slot = 1;
            _t.drop_children(path[i - 1]);
        }
    }

    void ip_set::add(const ip_address& a) {
        if (!a.is_valid()) {
            return;
        }
        ip_address x = a.unmap();
        add(ip_network(x.has_zone() ? x.with_zone(string()) : x, x.is_v4() ? 32 : 128));
    }

    void ip_set::remove(const ip_network& n) {
        array<uint8_t, 16> b;
        int32_t root;
        int bits, from;
        if (!detail::IpTrie::net_key(n, b, root, bits, from)) {
            return;
        }
        std::vector<int32_t> path = {root};
        int32_t at = root;
        for (int d = 0; d < bits; ++d) {
            if (_t.at(at).slot >= 0) {
                // a network held around it: split in its two halves, but
                // for ::ffff:0:0/96, which is IPv4's (mapped_parent): an
                // IPv6 network split there keeps the other half alone, as
                // add's merge counts it whole. The path never goes into
                // that /96: a network there of 96 bits or more is the IPv4
                // trie's
                _t.at(at).slot = -1;
                const int halves = detail::mapped_parent(b, root, d) ? 1 : 2;
                for (int k = 0; k < halves; ++k) {
                    int32_t c = _t.make();
                    _t.at(c).slot = 1;
                    _t.at(at).child[k] = c;
                }
            }
            const int k = detail::IpTrie::bit(b, from + d);
            int32_t c = _t.at(at).child[k];
            if (c < 0) {
                return;   // nothing of it held
            }
            at = c;
            path.push_back(at);
        }
        _t.at(at).slot = -1;
        _t.drop_children(at);
        _prune(path);
    }

    void ip_set::remove(const ip_address& a) {
        if (!a.is_valid()) {
            return;
        }
        ip_address x = a.unmap();
        remove(ip_network(x.has_zone() ? x.with_zone(string()) : x, x.is_v4() ? 32 : 128));
    }

    bool ip_set::contains(const ip_network& n) const noexcept {
        int32_t at;
        int bits;
        return _walk(n, at, bits) == 1;
    }

    void ip_set::clear() {
        _t.clear();
    }

    auto ip_set::networks() const -> vector<ip_network> {
        vector<ip_network> out;
        detail::each_slot(_t, [&out](const ip_network& n, int32_t) {
            out.push_back(n);
        });
        return out;
    }

    auto ip_set::to_string() const -> string {
        // the length first, then the text written in place: the string is
        // the only memory made (a list of the networks, a string of each
        // and a std::string of them all before, DESIGN 554)
        size_t size = 0;
        for (int32_t root : {0, 1}) {
            auto count = [&](const array<uint8_t, 16>& b, int depth) {
                size += (size ? 2 : 0) + detail::text_size(b, root, depth);
            };
            detail::walk_slots(_t, root, 0, root == 0 ? 96 : 0, 0, 0, count);
        }
        if (!size) {
            return string();
        }
        return sgcl::detail::StringAccess::filled<string>(size, [&](char* at) {
            const char* const start = at;
            const char* const end = at + size;
            for (int32_t root : {0, 1}) {
                auto write = [&](const array<uint8_t, 16>& b, int depth) {
                    detail::write_path(b, root, depth, at, start, end);
                };
                detail::walk_slots(_t, root, 0, root == 0 ? 96 : 0, 0, 0, write);
            }
            assert(at == end);
        });
    }

    bool operator==(const ip_set& a, const ip_set& b) noexcept {
        return detail::same_shape(a._t, 0, b._t, 0) && detail::same_shape(a._t, 1, b._t, 1);
    }

    void ip_set::_prune(const std::vector<int32_t>& path) {
        for (size_t i = path.size() - 1; i > 0; --i) {
            const auto& node = _t.at(path[i]);
            if (node.slot >= 0 || node.child[0] >= 0 || node.child[1] >= 0) {
                break;
            }
            auto& parent = _t.at(path[i - 1]);
            parent.child[parent.child[0] == path[i] ? 0 : 1] = -1;
            _t.free_node(path[i]);
        }
    }
}
