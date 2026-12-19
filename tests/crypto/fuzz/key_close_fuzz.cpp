//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// close() of the keys that hold their work against it (DESIGN 1001, 1035):
// jose::jwk, jose::jwk_set, sealer, openpgp::secret_key and pkcs12, in an
// order of uses, copies and closes the input chooses, on one thread or on
// two, against a model of which states are closed. The first byte picks the
// kind; every byte after it one operation (at most 64 of an input):
//
//   0 a use through a slot, 1 a use of the other form (with an expected
//   where the first throws, or the reverse), 2 a copy of a slot into a free
//   one (a handle's copy shares its state; openpgp's clone() is a state of
//   its own, a clone of a closed key throws), 3 a close through a slot,
//   4 a slot dropped, 5 a use on another thread beside a close here.
//
// The slot an operation takes is the byte's upper bits. What must hold:
// a use of a state the model has closed answers closed (errc::closed, the
// io form's io::errc::closed, std::logic_error where the form has no
// error), a use of an open one does what it does before any close (a
// signature that verifies, the plaintext back); a use racing a close of its
// state answers either way, and every later use closed; a close twice, a
// close through a copy, a copy of a closed handle change nothing else.
// pkcs12's slots also keep a signing_key taken while the file was open,
// which outlives its handle and follows the file's close. Anything else
// aborts.
//
// Whether a closed key's bytes are left in a freed block is not looked for
// here: ASan poisons a freed block, so reading it is the error it reports;
// the unit tests search the blocks freed by a close (tests/crypto/
// freed_watch.h: Pkcs12.CloseZeroesTheKeyAndTheSecrets, the jwk, sealer and
// openpgp close tests).
//
//   tests/fuzz/run.sh tests/crypto/fuzz/key_close_fuzz.cpp 60
#include <tests/expected_access.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/io.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <thread>

namespace {
    using namespace sgcl;
    namespace jose = crypto::jose;
    namespace pgp = crypto::openpgp;
    namespace x509 = crypto::x509;

    constexpr size_t Slots = 4;
    constexpr size_t MaxOps = 64;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "key_close_fuzz: %s\n", what);
            std::abort();
        }
    }

    span<const byte> bytes_of(const char* s) {
        return span<const byte>(reinterpret_cast<const byte*>(s), std::strlen(s));
    }

    const char* const Payload = "the data of every use";

    // What a use may answer: done as before any close, or closed
    struct May {
        bool done;
        bool closed;
    };

    enum class Answer { done, closed };

    void expect(Answer a, May m, const char* what) {
        check(a == Answer::done ? m.done : m.closed, what);
    }

    // An expected's answer: its value checked by `good`, errc::closed (or
    // io's) as closed, anything else a failure
    template<class E, class Good>
    Answer answer_of(const E& r, Good good, const char* what) {
        if (r) {
            check(good(*r), what);
            return Answer::done;
        }
        const auto& e = r.error();
        check(e.code() == crypto::errc::closed, what);
        return Answer::closed;
    }

    // A call without an error channel: std::logic_error as closed
    template<class F>
    Answer thrown_of(F f, const char* what) {
        try {
            check(f(), what);
            return Answer::done;
        } catch (const std::logic_error&) {
            return Answer::closed;
        }
    }

    // ---- the kinds ----------------------------------------------------------

    struct JwkKind {
        using Handle = jose::jwk;
        static constexpr bool shares = true;
        Handle first = jose::jwk::generate(jose::algorithm::es256);
        jose::jwk public_half = *jose::jwk::parse(first.to_json().as_string_view());
        string token = jose::jws::sign(bytes_of(Payload), first);

        Answer use(const Handle& h, bool other) const {
            if (!other) {
                return answer_of(jose::jws::verify(token, h), [](const vector<byte>& v) { return v.size() == std::strlen(Payload); },
                                 "jwk: jws::verify");
            }
            return thrown_of(
                [&] {
                    auto t = jose::jws::sign(bytes_of(Payload), h);
                    return jose::jws::verify(t, public_half).has_value();
                },
                "jwk: jws::sign");
        }

        static Handle copy(const Handle& h) {
            return h;
        }

        static void close(Handle& h) {
            h.close();
        }
    };

    struct JwkSetKind {
        using Handle = jose::jwk_set;
        static constexpr bool shares = true;
        jose::jwk key = jose::jwk::generate(jose::algorithm::es256);
        Handle first{key};
        string token = jose::jws::sign(bytes_of(Payload), key);

        Answer use(const Handle& h, bool other) const {
            if (!other) {
                return answer_of(jose::jws::verify(token, h), [](const vector<byte>& v) { return v.size() == std::strlen(Payload); },
                                 "jwk_set: jws::verify");
            }
            return thrown_of([&] { return !h.to_private_json().as_string_view().empty(); }, "jwk_set: to_private_json");
        }

        static Handle copy(const Handle& h) {
            return h;
        }

        static void close(Handle& h) {
            h.close();
        }
    };

    struct SealerKind {
        using Handle = crypto::sealer;
        static constexpr bool shares = true;
        static constexpr unsigned char Key[32] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3, 2, 3, 8, 4, 6, 2, 6, 4, 3, 3, 8, 3, 2, 7, 9, 5};
        Handle first = *crypto::sealer::from_key(span<const byte>(reinterpret_cast<const byte*>(Key), 32));
        vector<byte> sealed = first.seal(bytes_of(Payload), "p");

        Answer use(const Handle& h, bool other) const {
            if (!other) {
                return answer_of(h.open(sealed, "p"),
                                 [](const vector<byte>& v) { return v.size() == std::strlen(Payload) && std::memcmp(v.data(), Payload, v.size()) == 0; },
                                 "sealer: open");
            }
            return thrown_of([&] { return h.open(h.seal(bytes_of(Payload), "q"), "q").has_value(); }, "sealer: seal");
        }

        static Handle copy(const Handle& h) {
            return h;
        }

        static void close(Handle& h) {
            h.close();
        }
    };

    // A key in a list of one, the form decrypt takes; its copy a clone
    struct OpenPgpKind {
        using Handle = vector<pgp::secret_key>;
        static constexpr bool shares = false;
        Handle first = one(pgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}}));
        vector<pgp::certificate> to = certificate_of(first);
        vector<byte> message = *pgp::encrypt(bytes_of(Payload), to, {.armor = false});

        static Handle one(pgp::secret_key k) {
            Handle v;
            v.push_back(std::move(k));
            return v;
        }

        static vector<pgp::certificate> certificate_of(const Handle& h) {
            vector<pgp::certificate> c;
            c.push_back(h[0].public_certificate());
            return c;
        }

        Answer use(const Handle& h, bool other) const {
            if (!other) {
                return answer_of(pgp::decrypt(message, h),
                                 [](const pgp::decrypted& d) {
                                     return d.data.size() == std::strlen(Payload) && std::memcmp(d.data.as_span().data(), Payload, d.data.size()) == 0;
                                 },
                                 "openpgp: decrypt");
            }
            return thrown_of(
                [&] {
                    auto sig = pgp::sign(bytes_of(Payload), h[0], {.armor = false});
                    auto v = pgp::verify(bytes_of(Payload), sig, to);
                    return v.size() == 1 && v[0].valid;
                },
                "openpgp: sign");
        }

        // a clone: a state of its own; of a closed key, std::logic_error
        static Handle copy(const Handle& h) {
            return one(h[0].clone());
        }

        static void close(Handle& h) {
            h[0].close();
        }
    };

    // A file and a signing_key taken from it while it was open: the key
    // outlives the handle and follows the file's close
    struct Pkcs12Slot {
        crypto::pkcs12 file;
        x509::signing_key key;
    };

    struct Pkcs12Kind {
        using Handle = Pkcs12Slot;
        static constexpr bool shares = true;
        crypto::p256::private_key own = crypto::p256::private_key::generate();
        x509::certificate leaf = value_of(x509::create_certificate({.common_name = "leaf"}, own));
        Handle first = read(leaf, own);

        static Handle read(const x509::certificate& leaf, const crypto::p256::private_key& k) {
            x509::chain chain;
            chain.push_back(leaf);
            static constexpr char Pw[] = "pw";
            auto file = crypto::pkcs12::encode(k, chain, bytes_of(Pw), {.iterations = 1});
            auto p = crypto::pkcs12::parse(file, bytes_of(Pw));
            check(p.has_value(), "pkcs12: the file does not read");
            auto key = p->signing_key();
            return Handle{std::move(*p), std::move(key)};
        }

        Answer use(const Handle& h, bool other) const {
            if (!other) {
                // the key kept: the signing function's own error
                return answer_of(crypto::cades::sign(bytes_of(Payload), leaf, h.key), [](const vector<byte>& v) { return !v.empty(); },
                                 "pkcs12: cades::sign with the kept signing_key");
            }
            // through the file: its signing_key() throws once closed; a
            // close after it is cms::sign's errc::closed (DESIGN 1035)
            try {
                const x509::signing_key key = h.file.signing_key();
                return answer_of(crypto::cms::sign(bytes_of(Payload), leaf, key), [](const vector<byte>& v) { return !v.empty(); },
                                 "pkcs12: cms::sign through the file");
            } catch (const std::logic_error&) {
                return Answer::closed;
            }
        }

        // a copy of the handle and of the key kept (both share the file)
        static Handle copy(const Handle& h) {
            return Handle{h.file, h.key};
        }

        static void close(Handle& h) {
            h.file.close();
        }
    };

    // ---- the model and the run ---------------------------------------------

    template<class Kind>
    void run(const uint8_t* ops, size_t n) {
        Kind kind;
        std::array<std::optional<typename Kind::Handle>, Slots> slot;
        std::array<int, Slots> state{};            // the state a slot holds
        std::array<bool, Slots * MaxOps + 1> closed{};   // per state the model's answer
        int states = 1;
        slot[0].emplace(Kind::copy(kind.first));   // openpgp's: a clone, the fixture's own key no slot's
        state[0] = 0;
        auto may = [&](size_t s) { return closed[size_t(state[s])] ? May{false, true} : May{true, false}; };
        for (size_t i = 0; i < n && i < MaxOps; ++i) {
            const unsigned op = ops[i] % 6;
            const size_t a = (ops[i] >> 3) % Slots;
            const size_t b = (ops[i] >> 5) % Slots;
            switch (op) {
            case 0:
            case 1:
                if (slot[a]) {
                    expect(kind.use(*slot[a], op == 1), may(a), "a use answers as the model says");
                }
                break;
            case 2:
                if (slot[a] && !slot[b]) {
                    if constexpr (Kind::shares) {
                        slot[b].emplace(Kind::copy(*slot[a]));
                        state[b] = state[a];
                    } else {
                        bool thrown = false;
                        try {
                            slot[b].emplace(Kind::copy(*slot[a]));
                        } catch (const std::logic_error&) {
                            thrown = true;
                        }
                        check(thrown == closed[size_t(state[a])], "a clone throws exactly for a closed key");
                        if (!thrown) {
                            state[b] = states++;
                        }
                    }
                }
                break;
            case 3:
                if (slot[a]) {
                    Kind::close(*slot[a]);
                    closed[size_t(state[a])] = true;
                }
                break;
            case 4:
                slot[a].reset();
                break;
            case 5:
                if (slot[a] && slot[b]) {
                    // a use there, a close here: the use answers done only if
                    // it began before the close, and only of an open state
                    const May before = may(a);
                    const bool same = state[a] == state[b];
                    std::atomic<int> used{-1};
                    std::thread other([&] { used = kind.use(*slot[a], (ops[i] & 4) != 0) == Answer::done ? 1 : 0; });
                    Kind::close(*slot[b]);
                    other.join();
                    closed[size_t(state[b])] = true;
                    const May allowed = same ? May{before.done, true} : before;
                    expect(used == 1 ? Answer::done : Answer::closed, allowed, "a use beside a close answers either way, and only so");
                    if (same) {
                        expect(kind.use(*slot[a], false), May{false, true}, "a use after the close answers closed");
                    }
                }
                break;
            }
        }
        // every slot still answers as the model says, both forms
        for (size_t s = 0; s < Slots; ++s) {
            if (slot[s]) {
                expect(kind.use(*slot[s], false), may(s), "a use at the end answers as the model says");
                expect(kind.use(*slot[s], true), may(s), "the other form at the end answers as the model says");
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    const uint8_t* ops = data + 1;
    const size_t n = size - 1;
    switch (data[0] % 5) {
    case 0:
        run<JwkKind>(ops, n);
        break;
    case 1:
        run<JwkSetKind>(ops, n);
        break;
    case 2:
        run<SealerKind>(ops, n);
        break;
    case 3:
        run<OpenPgpKind>(ops, n);
        break;
    default:
        run<Pkcs12Kind>(ops, n);
        break;
    }
    return 0;
}
