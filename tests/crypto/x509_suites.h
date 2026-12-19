//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the two outside suites of X.509 path validation share
// (tests/crypto/x509_pkits.cpp, tests/crypto/x509_limbo.cpp; DESIGN 1207):
// where the suites lie (~/Programming/oracles, or $SGCL_ORACLES), a file
// read whole through the library, and the check of revocation a program
// makes with the library's interface when CRLs come with a path: every
// certificate below the root of the chain verify() returned must have a
// status from a CRL of its issuer's name (RFC 5280 §6.3 through
// revocation_list::status_of), revoked or none being a refusal.
#pragma once

#include <tests/crypto/x509_common.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/io/file.h>
#include <sgcl/time/datetime.h>

#include <cstdlib>
#include <string>

namespace x509_suites {
    namespace x509 = sgcl::crypto::x509;
    using sgcl::string;
    using sgcl::vector;
    using x509::reason;

    // The directory of the oracles: $SGCL_ORACLES, else ~/Programming/oracles
    inline std::string oracle_root() {
        if (const char* o = std::getenv("SGCL_ORACLES"); o && *o) {
            return o;
        }
        if (const char* home = std::getenv("HOME")) {
            return std::string(home) + "/Programming/oracles";
        }
        return {};
    }

    // A file of the oracles read whole, or nothing when it is not there
    inline sgcl::optional<vector<sgcl::byte>> oracle_file(const std::string& path) {
        std::string root = oracle_root();
        if (root.empty()) {
            return sgcl::nullopt;
        }
        auto bytes = sgcl::io::read_file(root + "/" + path);
        if (!bytes) {
            return sgcl::nullopt;
        }
        return std::move(*bytes);
    }

    inline bool same_bytes(sgcl::slice<const sgcl::byte> a, sgcl::slice<const sgcl::byte> b) {
        return a.size() == b.size() && (a.size() == 0 || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }

    // What the CRLs of a case say of a chain: empty when every certificate
    // below the root has the status good, else why not ("revoked", or the
    // first error of the lists that could not say). A certificate's lists
    // are those of its issuer's name; the key that signed one may be the
    // chain's issuer or another certificate of the case of that name (a CA
    // with a key for its CRLs, a key rolled over), which is then verified
    // itself, under the same options and these same CRLs (depth bounds the
    // recursion: a CRL signer whose own status rests on another). Where the
    // issuer has delta CRLs, a complete list and a delta of it decide
    // together when status_of takes the pair; else the complete list alone
    class revocation {
    public:
        revocation(const vector<x509::revocation_list>& crls, const vector<x509::certificate>& given, const x509::verify_options& options, sgcl::time::datetime at)
        : _crls(crls), _given(given), _options(options), _at(at) {
        }

        std::string check(const x509::chain& chain, int depth = 0) const {
            for (size_t i = 0; i + 1 < chain.size(); ++i) {
                if (std::string why = _status(chain[i], chain[i + 1], depth); !why.empty()) {
                    return why;
                }
            }
            return {};
        }

    private:
        const vector<x509::revocation_list>& _crls;
        const vector<x509::certificate>& _given;
        const x509::verify_options& _options;
        sgcl::time::datetime _at;

        std::string _status(const x509::certificate& c, const x509::certificate& issuer, int depth) const {
            bool good = false;
            std::string first;
            auto note = [&](const sgcl::expected<x509::revocation_status, sgcl::crypto::error>& r) {
                if (r) {
                    if (*r == x509::revocation_status::revoked) {
                        return true;
                    }
                    good = good || *r == x509::revocation_status::good;
                } else if (first.empty()) {
                    first = std::string(x509_test::reason_name(r.error().reason())) + ": " + std::string(r.error().message().as_string_view());
                }
                return false;
            };
            // the keys that may have signed a list of the issuer's name
            vector<x509::certificate> signers;
            signers.push_back(issuer);
            for (const auto& g : _given) {
                if (g == issuer || !same_bytes(g.raw_subject(), c.raw_issuer())) {
                    continue;
                }
                if (depth >= 3) {
                    continue;
                }
                auto path = g.verify(_options);
                if (!path || !check(*path, depth + 1).empty()) {
                    continue;
                }
                signers.push_back(g);
            }
            for (const auto& list : _crls) {
                if (list.is_delta() || !same_bytes(list.raw_issuer(), c.raw_issuer())) {
                    continue;
                }
                for (const auto& signer : signers) {
                    bool decided = false;
                    for (const auto& delta : _crls) {
                        if (!delta.is_delta() || !same_bytes(delta.raw_issuer(), c.raw_issuer())) {
                            continue;
                        }
                        auto r = list.status_of(c, signer, delta, _at);
                        if (note(r)) {
                            return "revoked";
                        }
                        decided = decided || r.has_value();
                    }
                    if (!decided && note(list.status_of(c, signer, _at))) {
                        return "revoked";
                    }
                }
            }
            if (good) {
                return {};
            }
            return first.empty() ? "no CRL of the issuer's name" : first;
        }
    };
}
