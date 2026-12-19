//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ip_set and net::prefix_map<T> against a plain list of networks
// scanned in full, on operations read from any bytes (libFuzzer's own
// buffer): each operation a byte of kind (add, remove, insert, erase; IPv4
// or IPv6), a byte of prefix length and the address's 4 or 16 bytes. What
// must hold: every address of the operations, and its neighbours, is in the
// set exactly when the last operation covering it added it; the map's
// lookup is the longest prefix inserted and not erased, with its value; the
// set's networks never overlap and give the same set back, so does its
// text through parse (IPv4-mapped addresses, looked up as IPv4, left out;
// an IPv4-mapped network of 96 bits or more is its IPv4 network, in the
// model as in the set). Built with libFuzzer (tests/fuzz/run.sh
// tests/net/fuzz/ip_set_fuzz.cpp) or replayed by the library's own driver
// (tests/fuzz/driver.cpp).
#include <sgcl/net/ip_set.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <vector>

namespace {
    using namespace sgcl;
    using net::ip_address;
    using net::ip_network;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Op {
        int kind;   // 0 add, 1 remove, 2 insert, 3 erase
        ip_network n;
        int value;
    };

    ip_address flipped(const ip_address& a, int bit) {
        array<uint8_t, 16> b = a.bytes();
        b[size_t(bit / 8)] ^= uint8_t(0x80 >> (bit % 8));
        if (a.is_v4()) {
            return ip_address::v4(b[12], b[13], b[14], b[15]);
        }
        return ip_address::v6(b);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    net::ip_set s;
    net::prefix_map<int> m;
    std::vector<Op> ops;
    size_t at = 0;
    while (at + 2 <= size && ops.size() < 64) {
        const uint8_t kind = data[at];
        const bool four = (kind & 0x10) == 0;
        const size_t len = four ? 4 : 16;
        if (at + 2 + len > size) {
            break;
        }
        const int bits = data[at + 1] % (four ? 33 : 129);
        ip_address a;
        if (four) {
            a = ip_address::v4(data[at + 2], data[at + 3], data[at + 4], data[at + 5]);
        } else {
            array<uint8_t, 16> b;
            for (size_t i = 0; i < 16; ++i) {
                b[i] = data[at + 2 + i];
            }
            a = ip_address::v6(b);
        }
        at += 2 + len;
        ip_network n = ip_network(a, bits).masked();
        if (n.address().is_v4_mapped() && n.bits() >= 96) {
            n = ip_network(n.address().unmap(), n.bits() - 96);   // kept as its IPv4 network: the model's the same
        }
        Op op{kind & 3, n, int(ops.size())};
        switch (op.kind) {
            case 0: s.add(n); break;
            case 1: s.remove(n); break;
            case 2: m.insert_or_assign(n, op.value); break;
            case 3: (void)m.erase(n); break;
        }
        ops.push_back(op);
    }
    auto in_set = [&](const ip_address& a) {
        bool r = false;
        for (auto& o : ops) {
            if (o.kind < 2 && o.n.contains(a)) {
                r = o.kind == 0;
            }
        }
        return r;
    };
    // the map's model: the networks inserted and not erased since, the last value of each
    auto in_map = [&](const ip_address& a, int& value, int& bits) {
        bool found = false;
        bits = -1;
        for (size_t i = 0; i < ops.size(); ++i) {
            const Op& o = ops[i];
            if (o.kind != 2 || !o.n.contains(a) || o.n.bits() <= bits) {
                continue;
            }
            bool live = true;
            int v = o.value;
            for (size_t j = i + 1; j < ops.size(); ++j) {
                if (ops[j].n == o.n) {
                    if (ops[j].kind == 3) {
                        live = false;
                    } else if (ops[j].kind == 2) {
                        live = true;
                        v = ops[j].value;
                    }
                }
            }
            // a later insert of the same network was scanned from its own index too: keep the last
            if (live) {
                found = true;
                bits = o.n.bits();
                value = v;
            }
        }
        return found;
    };
    for (auto& o : ops) {
        const ip_address base = o.n.address();
        const int width = base.is_v4() ? 32 : 128;
        for (int k = -1; k < 3; ++k) {
            ip_address a = base;
            if (k >= 0) {
                int bit = o.n.bits() + k;
                if (bit >= width) {
                    continue;
                }
                a = flipped(base, base.is_v4() ? 96 + bit : bit);
            }
            if (a.is_v6() && a.unmap().is_v4()) {
                continue;   // looked up as its IPv4 address, which the list's model does not do
            }
            check(s.contains(a) == in_set(a));
            int value = 0, bits = 0;
            const bool want = in_map(a, value, bits);
            const int* got = m.lookup(a);
            check((got != nullptr) == want);
            if (got) {
                check(*got == value);
                auto p = m.lookup_prefix(a);
                check(p && p->first.bits() == bits && p->second == value);
            }
        }
    }
    // the memory mode measures the set's list, its text and the text read
    // back once each (tests/fuzz/memory.h); the set made again of its list
    // and the comparisons are that work again (== walks both tries and
    // allocates nothing since later-net L8; it listed both sides before),
    // whose memory, counted whole, set the row at six lists (fuzz-mem review)
    auto list = s.networks();
    for (size_t i = 1; i < list.size(); ++i) {
        check(!list[i - 1].overlaps(list[i]));
    }
    const string text = s.to_string();
    auto back = net::ip_set::parse(text);
    sgcl_fuzz::unmetered again;
    check(net::ip_set(list) == s);
    check(back && *back == s);
    return 0;
}
