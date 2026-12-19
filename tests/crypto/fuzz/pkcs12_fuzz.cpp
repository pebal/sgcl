//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// PKCS #12 on any bytes. The input is read as a file under the password
// "pw" (the seeds are files under it, OpenSSL's of every kind of key and the
// module's, and one without its MAC), the derivations capped at 4096
// iterations each and 16384 in all so that a mutated count or a file of
// many encrypted parts does not stall the run: nothing crashes or reads out
// of bounds, a file read has a key that signs for its leaf or no key, and a
// file without a valid MAC under "pw" is refused. A file refused for having
// no MAC at all is read again with allow_no_mac, so that the bags of the
// no_mac seed and of mutations that drop the MacData are read (a MAC that is
// there and wrong is refused with the option too: allow_no_mac skips only
// an absent one); a file read without the option reads with it. Then the
// input as a password: a file of a fixed key and certificate written under
// it reads back under it alone, and a store of the input as a secret reads
// back to it. Every secret of a file read is read, and its name finds it.
//
//   tests/fuzz/run.sh tests/crypto/fuzz/pkcs12_fuzz.cpp 300
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/crypto/secret_of.h>
#include <tests/fuzz/input.h>
#include <sgcl/core/box.h>
#include <sgcl/crypto/pkcs12.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace x509 = sgcl::crypto::x509;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "pkcs12_fuzz: %s\n", what);
            std::abort();
        }
    }

    struct Fixed {
        crypto::ed25519::private_key key = crypto::ed25519::private_key::from_seed(text_bytes("a fixed seed of 32 bytes .......")).value();
        x509::chain chain;

        Fixed() {
            x509::certificate_template t;
            t.common_name = "fuzz";
            chain.push_back(value_of(x509::create_certificate(t, key)));
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const box<Fixed> fixed(std::in_place);
    const span<const byte> input(reinterpret_cast<const byte*>(data), size);
    // the forms that keep (they parse through asn1::parse) read a slice of a
    // buffer of exactly the input's size (DESIGN 826, 832)
    const sgcl_fuzz::exact exact(data, size);
    const slice<const byte> owned = exact.bytes();
    auto read = [&](bool allow_no_mac) {
        auto p = crypto::pkcs12::parse(owned, crypto::secret_text("pw").as_span(), {.max_iterations = 4096, .max_total_iterations = 16384, .allow_no_mac = allow_no_mac});
        if (p) {
            (void)p->friendly_name();
            if (p->key_kind() != x509::key_kind::none) {
                auto der = p->signing_key().public_key_der();
                check(!der.empty(), "a key without a public half");
                check(p->key_pkcs8().size() > 0, "a key without its PKCS #8");
            }
            // every secret readable, and found by its name as the first of it
            for (size_t i = 0; i < p->secret_count(); ++i) {
                auto name = p->secret_name(i);
                (void)p->secret_algorithm(i);
                auto value = p->secret(i);
                auto by_name = p->secret(name);
                check(bool(by_name), "a secret not found by its name");
                bool first = true;
                for (size_t j = 0; j < i; ++j) {
                    first = first && p->secret_name(j) != name;
                }
                check(!first || *by_name == value, "a secret's name finds another's bytes");
            }
        }
        return p;
    };
    auto strict = read(false);
    if (!strict && strict.error().code() == crypto::errc::authentication && strict.error().message().as_string_view().find("has no MAC") != std::string_view::npos) {
        (void)read(true);
    } else if (strict) {
        check(bool(read(true)), "a file read without allow_no_mac does not read with it");
    }
    if (size <= 64) {
        auto file = crypto::pkcs12::encode(fixed->key, fixed->chain, input, {.iterations = 1});
        auto back = crypto::pkcs12::parse(file, input);
        check(bool(back), "a file written under a password does not read under it");
        check(back->key_kind() == x509::key_kind::ed25519 && back->certificates().size() == 1, "a file reads to other contents");
        const char other[] = "another password";
        if (size != sizeof other - 1 || std::memcmp(data, other, size) != 0) {
            check(!crypto::pkcs12::parse(file, crypto::secret_text("another password").as_span()), "a file reads under another password");
        }
        // the input as a secret of a store under it: read back to the same bytes
        crypto::pkcs12::secret_entry entry[] = {{.name = "fuzz", .algorithm = "2.16.840.1.101.3.4.1", .value = secret_of(input)}};
        auto store = crypto::pkcs12::parse(crypto::pkcs12::encode_secrets(entry, input, {.iterations = 1}), input);
        check(bool(store) && store->secret_count() == 1, "a store written does not read");
        auto s = store->secret(0);
        check(s.size() == size && (size == 0 || std::memcmp(s.as_span().data(), data, size) == 0), "a secret reads to other bytes");
    }
    return 0;
}
