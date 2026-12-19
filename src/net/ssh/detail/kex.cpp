//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/ssh/detail/kex.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/rsa_math.h>
#include <src/net/ssh/detail/cipher.h>
#include <src/net/ssh/detail/kex.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/modp.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::net::ssh::detail {
    constinit std::atomic<void (*)(const void*, size_t)> KexProbe::heard{nullptr};

    Preferences default_preferences() {
        Preferences p;
        for (const auto& k : kex_table) {
            p.kex.emplace_back(k.name);
        }
        for (const auto& a : alg_table) {
            p.host_key.emplace_back(a.name);
        }
        for (const auto& c : cipher_table) {
            p.ciphers.emplace_back(c.name);
        }
        for (const auto& m : mac_table) {
            p.macs.emplace_back(m.name);
        }
        p.compression = {"none"};
        return p;
    }

    DhGroup::DhGroup(KexKind kind)
    : _p(kind == KexKind::dh14 ? modp2048 : modp4096)
    , _bytes(kind == KexKind::dh14 ? 256 : 512)
    , _k(_bytes / 8)
    , _words(4 * _k + crypto::detail::bn::pow_scratch(_k) + 8) {
        using namespace crypto::detail::bn;
        Word* m = _words.data();
        from_be(m, _k, _p, _bytes);
        _m0inv = mont_m0inv(m[0]);
        mont_constants(m + _k, m + 2 * _k, m, _k, _m0inv, _scratch());
    }
}
