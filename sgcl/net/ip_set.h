//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

// Sets and maps of IP networks with lookups by the longest prefix: an
// allow or deny list of networks (the trusted proxies of a server, the
// clients of a SOCKS5 proxy), a routing table, a GeoIP table. Go's
// netipx.IPSet and bart.Table, outside Go's standard library.
//
// Both are binary tries of the address's bits, one for IPv4 and one for
// IPv6: a lookup walks at most 32 or 128 nodes, whatever the number of
// networks held. The nodes are plain words in one block (no tracked word
// in them), reused after a removal.
namespace sgcl::inline v1::net {
    namespace detail {
        // The trie under ip_set and prefix_map: nodes by index, node 0 the
        // root of IPv4, node 1 of IPv6; `slot` a node's mark (ip_set: 1,
        // the whole subtree in) or its value's index (prefix_map); -1 none
        class IpTrie {
        public:
            struct Node {
                int32_t child[2] = {-1, -1};
                int32_t slot = -1;
            };

            IpTrie() {
                _nodes.resize(2);
            }

            // The address's bytes and its family's root and width; false for
            // no address. An IPv4-mapped address is its IPv4 address, a zone ignored
            SGCL_INLINE_HOT static bool key(const ip_address& a, array<uint8_t, 16>& b, int32_t& root, int& width, int& from) noexcept {
                if (!a.is_valid()) {
                    return false;
                }
                ip_address x = a.unmap();
                b = x.bytes();
                const bool v4 = x.is_v4();
                root = v4 ? 0 : 1;
                width = v4 ? 32 : 128;
                from = v4 ? 96 : 0;   // the first bit of the bytes in use
                return true;
            }

            // A network's family: its own; an IPv4-mapped network of 96
            // bits or more (::ffff:10.0.0.0/104) is its IPv4 network
            // (10.0.0.0/8), where its addresses are looked up, so that a
            // list written in the mapped form holds them
            SGCL_INLINE_HOT static bool net_key(const ip_network& n, array<uint8_t, 16>& b, int32_t& root, int& bits, int& from) noexcept {
                if (!n.is_valid()) {
                    return false;
                }
                ip_address x = n.masked().address();
                bits = n.bits();
                if (x.is_v4_mapped() && bits >= 96) {
                    x = x.unmap();
                    bits -= 96;
                }
                b = x.bytes();
                const bool v4 = x.is_v4();
                root = v4 ? 0 : 1;
                from = v4 ? 96 : 0;
                return true;
            }

            SGCL_INLINE_HOT static int bit(const array<uint8_t, 16>& b, int i) noexcept {
                return (b[size_t(i >> 3)] >> (7 - (i & 7))) & 1;
            }

            SGCL_API int32_t make();

            // The subtree under n given back (n itself kept)
            SGCL_API void drop_children(int32_t n);

            // A node given back (its parent no longer points at it)
            SGCL_API void free_node(int32_t n);

            SGCL_INLINE_HOT Node& at(int32_t n) noexcept {
                return _nodes[size_t(n)];
            }

            SGCL_INLINE_HOT const Node& at(int32_t n) const noexcept {
                return _nodes[size_t(n)];
            }

            SGCL_API void clear();

        private:
            std::vector<Node> _nodes;
            std::vector<int32_t> _free;
        };

        // The network of a node: the path's bits, the rest zero
        SGCL_API ip_network network_of(const array<uint8_t, 16>& b, int32_t root, int depth);

        // Every node with a slot, in the order of their networks (IPv4
        // first, then by address, a shorter prefix before a longer one)
        template<class F>
        inline void each_slot_at(const IpTrie& t, int32_t root, int32_t node, int depth, int from, array<uint8_t, 16>& b, F& f) {
            const auto& x = t.at(node);
            if (x.slot >= 0) {
                f(network_of(b, root, depth), x.slot);
            }
            const int i = from + depth;
            for (int k = 0; k < 2; ++k) {
                if (x.child[k] >= 0) {
                    if (k) {
                        b[size_t(i >> 3)] |= uint8_t(0x80 >> (i & 7));
                    }
                    // rules-lint: ok 128 levels: a node lies at its prefix's bit, at most the 128 of an address, whatever the networks added
                    each_slot_at(t, root, x.child[k], depth + 1, from, b, f);
                    b[size_t(i >> 3)] &= uint8_t(~(0x80 >> (i & 7)));
                }
            }
        }

        template<class F>
        inline void each_slot(const IpTrie& t, F&& f) {
            for (int32_t root : {0, 1}) {
                array<uint8_t, 16> b = {};
                each_slot_at(t, root, root, 0, root == 0 ? 96 : 0, b, f);
            }
        }
    }

    // A set of IP addresses held as networks (Go's netipx.IPSet): networks
    // added and removed, an address or a whole network looked up in at
    // most 32 or 128 steps. Kept in its fewest networks: 10.0.0.0/9 and
    // 10.128.0.0/9 added are 10.0.0.0/8; 10.1.0.0/16 removed from it
    // leaves the networks around it. An IPv4-mapped address is looked up
    // as its IPv4 address and a zone is ignored; an IPv4-mapped network of
    // 96 bits or more is its IPv4 network (::ffff:10.0.0.0/104 is
    // 10.0.0.0/8), a shorter one stays IPv6; among the IPv6 networks
    // ::ffff:0:0/96 counts as neither held nor free (::fffe:0:0/96 alone
    // is listed as ::fffe:0:0/95). A value: a copy is another set; no
    // tracked word inside
    class ip_set {
    public:
        ip_set() = default;

        SGCL_API ip_set(std::initializer_list<ip_network> networks);

        SGCL_API explicit ip_set(const vector<ip_network>& networks);

        // The set a literal spells: parse's value or its
        // bad_expected_access<io::error> (DESIGN 234)
        SGCL_API explicit ip_set(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit ip_set(const char (&text)[N])
        : ip_set(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        ip_set(std::nullptr_t) = delete;

        // Networks ("10.0.0.0/8") and addresses ("192.0.2.1", a network of
        // one) parted by commas or blanks; net::errc::invalid_address for
        // anything else
        SGCL_API static expected<ip_set, io::error> parse(string_view text) noexcept;

        // The network's addresses in; an empty network adds nothing
        SGCL_API void add(const ip_network& n);

        // One address, a network of 32 or 128 bits
        SGCL_API void add(const ip_address& a);

        // The network's addresses out; the networks around it stay, but for
        // ::ffff:0:0/96, IPv4's network, which an IPv6 network split there
        // leaves out (and add counts back in)
        SGCL_API void remove(const ip_network& n);

        SGCL_API void remove(const ip_address& a);

        // Whether the address is in
        SGCL_INLINE_HOT bool contains(const ip_address& a) const noexcept {
            array<uint8_t, 16> b;
            int32_t at;
            int width, from;
            if (!detail::IpTrie::key(a, b, at, width, from)) {
                return false;
            }
            for (int d = 0;; ++d) {
                const auto& node = _t.at(at);
                if (node.slot >= 0) {
                    return true;
                }
                if (d == width) {
                    return false;
                }
                at = node.child[detail::IpTrie::bit(b, from + d)];
                if (at < 0) {
                    return false;
                }
            }
        }

        // Whether every address of the network is in
        SGCL_API bool contains(const ip_network& n) const noexcept;

        // Whether an address of the network is in
        SGCL_API bool overlaps(const ip_network& n) const noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            for (int32_t root : {0, 1}) {
                const auto& node = _t.at(root);
                if (node.slot >= 0 || node.child[0] >= 0 || node.child[1] >= 0) {
                    return false;
                }
            }
            return true;
        }

        SGCL_API void clear();

        // The fewest networks that hold the set, IPv4 first, by address
        SGCL_API vector<ip_network> networks() const;

        // "10.0.0.0/8, 192.0.2.0/24": the networks, parted by ", "; "" for
        // the empty set. Written from the trie into the string alone (its
        // length counted first): no list of networks made
        SGCL_API string to_string() const;

        // The same addresses: the two tries compared node by node (a set
        // kept in its fewest networks has one shape), nothing allocated
        SGCL_API friend bool operator==(const ip_set& a, const ip_set& b) noexcept;

    private:
        // 1: the network is within one held; 0: not, `at` the node of its
        // prefix (its subtree below); -1: no node on its path
        SGCL_API int _walk(const ip_network& n, int32_t& at, int& bits) const noexcept;

        // The nodes left with nothing under them given back, from the end of the path up
        SGCL_API void _prune(const std::vector<int32_t>& path);

        detail::IpTrie _t;
    };

    // A map from IP networks to values with a lookup by the longest prefix
    // (a routing table, Go's bart.Table): lookup(address) gives the value of
    // the most specific network that holds the address, in at most 32 or
    // 128 steps. A network is a key as masked (10.1.2.3/8 is 10.0.0.0/8);
    // an IPv4-mapped address is looked up as its IPv4 address, a zone is
    // ignored; an IPv4-mapped network of 96 bits or more is its IPv4
    // network, one key with it (::ffff:10.0.0.0/104 and 10.0.0.0/8), a
    // shorter one stays IPv6. A value, as std::map is: a copy copies the values
    template<class T>
    class prefix_map {
    public:
        prefix_map() = default;

        prefix_map(std::initializer_list<pair<ip_network, T>> entries) {
            for (auto& e : entries) {
                insert_or_assign(e.first, e.second);
            }
        }

        // The network's value set (an existing one replaced); an empty
        // network is no key: nothing done
        void insert_or_assign(const ip_network& n, T value) {
            array<uint8_t, 16> b;
            int32_t at;
            int bits, from;
            if (!detail::IpTrie::net_key(n, b, at, bits, from)) {
                return;
            }
            for (int d = 0; d < bits; ++d) {
                const int k = detail::IpTrie::bit(b, from + d);
                int32_t c = _t.at(at).child[k];
                if (c < 0) {
                    c = _t.make();
                    _t.at(at).child[k] = c;
                }
                at = c;
            }
            auto& node = _t.at(at);
            if (node.slot >= 0) {
                _values[size_t(node.slot)] = std::move(value);
                return;
            }
            if (!_free_values.empty()) {
                node.slot = _free_values.back();
                _free_values.pop_back();
                _values[size_t(node.slot)] = std::move(value);
            } else {
                node.slot = int32_t(_values.size());
                _values.push_back(std::move(value));
            }
            ++_size;
        }

        // The network's entry out; whether there was one
        bool erase(const ip_network& n) {
            array<uint8_t, 16> b;
            int32_t at;
            int bits, from;
            if (!detail::IpTrie::net_key(n, b, at, bits, from)) {
                return false;
            }
            std::vector<int32_t> path = {at};
            for (int d = 0; d < bits; ++d) {
                at = _t.at(at).child[detail::IpTrie::bit(b, from + d)];
                if (at < 0) {
                    return false;
                }
                path.push_back(at);
            }
            auto& node = _t.at(at);
            if (node.slot < 0) {
                return false;
            }
            _values[size_t(node.slot)] = T();
            _free_values.push_back(node.slot);
            node.slot = -1;
            --_size;
            for (size_t i = path.size() - 1; i > 0; --i) {
                const auto& x = _t.at(path[i]);
                if (x.slot >= 0 || x.child[0] >= 0 || x.child[1] >= 0) {
                    break;
                }
                auto& parent = _t.at(path[i - 1]);
                parent.child[parent.child[0] == path[i] ? 0 : 1] = -1;
                _t.free_node(path[i]);
            }
            return true;
        }

        // The value of the network itself (not the longest prefix); null when it is no key
        const T* find(const ip_network& n) const noexcept {
            array<uint8_t, 16> b;
            int32_t at;
            int bits, from;
            if (!detail::IpTrie::net_key(n, b, at, bits, from)) {
                return nullptr;
            }
            for (int d = 0; d < bits; ++d) {
                at = _t.at(at).child[detail::IpTrie::bit(b, from + d)];
                if (at < 0) {
                    return nullptr;
                }
            }
            const int32_t s = _t.at(at).slot;
            return s >= 0 ? &_values[size_t(s)] : nullptr;
        }

        T* find(const ip_network& n) noexcept {
            return const_cast<T*>(static_cast<const prefix_map&>(*this).find(n));
        }

        // The value of the longest network that holds the address; null for none
        SGCL_INLINE_HOT const T* lookup(const ip_address& a) const noexcept {
            int32_t s = _lookup(a, nullptr);
            return s >= 0 ? &_values[size_t(s)] : nullptr;
        }

        // The same with that network
        optional<pair<ip_network, T>> lookup_prefix(const ip_address& a) const {
            int depth = 0;
            int32_t s = _lookup(a, &depth);
            if (s < 0) {
                return nullopt;
            }
            ip_address x = a.unmap();
            ip_network n = ip_network(x.has_zone() ? x.with_zone(string()) : x, depth).masked();
            return pair<ip_network, T>(n, _values[size_t(s)]);
        }

        SGCL_INLINE_HOT bool contains(const ip_address& a) const noexcept {
            return _lookup(a, nullptr) >= 0;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        void clear() {
            _t.clear();
            _values.clear();
            _free_values.clear();
            _size = 0;
        }

        // Every entry, IPv4 first, by address, a shorter prefix before a longer one
        vector<pair<ip_network, T>> entries() const {
            vector<pair<ip_network, T>> out;
            detail::each_slot(_t, [&](const ip_network& n, int32_t s) {
                out.push_back(pair<ip_network, T>(n, _values[size_t(s)]));
            });
            return out;
        }

    private:
        SGCL_INLINE_HOT int32_t _lookup(const ip_address& a, int* depth_out) const noexcept {
            array<uint8_t, 16> b;
            int32_t at;
            int width, from;
            if (!detail::IpTrie::key(a, b, at, width, from)) {
                return -1;
            }
            int32_t best = -1;
            int best_depth = 0;
            for (int d = 0;; ++d) {
                const auto& node = _t.at(at);
                if (node.slot >= 0) {
                    best = node.slot;
                    best_depth = d;
                }
                if (d == width) {
                    break;
                }
                at = node.child[detail::IpTrie::bit(b, from + d)];
                if (at < 0) {
                    break;
                }
            }
            if (depth_out) {
                *depth_out = best_depth;
            }
            return best;
        }

        detail::IpTrie _t;
        vector<T> _values;
        std::vector<int32_t> _free_values;
        size_t _size = 0;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ip_set) == 48);
    static_assert(alignof(sgcl::net::ip_set) == 8);
}
#endif
// ABI layout end
