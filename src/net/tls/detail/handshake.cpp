//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/handshake.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/prf.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::tls::detail {
    auto ClientHandshake::change_cipher_spec() noexcept -> const Step& {
        _step.clear();
        if (_state == State::wait12_ccs) {
            _push_install12(Action::Kind::install_read, _s->server_keys);
            _s->server_keys.wipe();
            _state = State::wait12_finished;
            return _step;
        }
        if (_tls12 && _state != State::failed) {
            return _fail(Alert{AlertDescription::unexpected_message, 0, "a change_cipher_spec out of order"});
        }
        return _step;
    }

    ExportAnswer ClientHandshake::export_keying_material(string_view label, span<const byte> context, span<byte> out) const noexcept {
        if (!_exportable) {
            return ExportAnswer::unavailable;
        }
        return export_keying(_export_hash, _exporter, _exporter12 ? _randoms : nullptr, label, context, out);
    }

    ExportAnswer export_keying(Hash h, const Secret& exporter, const uint8_t* randoms12, string_view label, span<const byte> context,
                               span<byte> out) noexcept {
        if (!export_arguments(label, context.size(), out.size(), hash_size(h))) {
            return ExportAnswer::refused;
        }
        char c_label[MaxLabel + 1];   // the engines' labels are C text: the label holds no NUL (export_arguments)
        sgcl::detail::copy_bytes(c_label, label.data(), label.size());
        c_label[label.size()] = '\0';
        if (randoms12) {
            export12(h, exporter, randoms12, c_label, context, out);
            return ExportAnswer::done;
        }
        return export13(h, exporter, c_label, context, out) ? ExportAnswer::done : ExportAnswer::refused;
    }

    void export12(Hash h, const Secret& master, const uint8_t* randoms, const char* label, span<const byte> context, span<byte> out) noexcept {
        // an empty context is none: the randoms alone (RFC 5705 §4, Go's
        // nil context, OpenSSL's use_context 0)
        std::vector<byte> seed(context.empty() ? 64 : 64 + 2 + context.size());
        std::memcpy(seed.data(), randoms, 64);
        if (!context.empty()) {
            seed[64] = byte(uint8_t(context.size() >> 8));
            seed[65] = byte(uint8_t(context.size()));
            sgcl::detail::copy_bytes(seed.data() + 66, context.data(), context.size());
        }
        prf12(h, out, master.view(), label, bytes_of(reinterpret_cast<const uint8_t*>(seed.data()), seed.size()));
    }
}

namespace sgcl::inline v1::net::tls::detail {
    expected<void, Alert> ClientHandshake::_verify_dane(const crypto::x509::chain& chain, const string& name) {
        if (chain.empty()) {
            return unexpected(Alert{AlertDescription::bad_certificate, 0, "DANE: no certificate"});
        }
        const auto& leaf = chain[0];
        // DANE-EE (3): the leaf itself, nothing else checked (RFC 7671 §5.1)
        for (const auto& t : _settings.dane) {
            if (t.usage == net::dns::tlsa_usage::dane_ee && t.matches(leaf)) {
                _result.dane = t;
                _result.verified = true;
                _result.verified_chain = chain;
                return {};
            }
        }
        auto verify_to = [&](const crypto::x509::certificate_pool& roots) -> expected<crypto::x509::chain, crypto::error> {
            crypto::x509::verify_options o;
            o.roots = roots;
            for (size_t i = 1; i < chain.size(); ++i) {
                o.intermediates.add(chain[i]);
            }
            array<uint8_t, 16> address{};
            vector<byte> ip_bytes;
            if (is_ip_literal(name)) {
                if (auto ip = ip_address::parse(name)) {
                    address = ip->bytes();
                    const bool v4 = ip->is_v4();
                    // the field keeps its bytes with their owner (DESIGN 838 pt 2, 827): a
                    // copy of the address's 4 or 16, alive until the verification ends
                    const byte* at = reinterpret_cast<const byte*>(address.data()) + (v4 ? 12 : 0);
                    ip_bytes = vector<byte>(at, at + (v4 ? 4 : 16));
                    o.ip = ip_bytes.as_slice();
                }
            } else {
                o.dns_name = name;
            }
            o.time = _clock();
            return leaf.verify(o);
        };
        // DANE-TA (2): the anchor a certificate of the chain sent (or the record's full certificate), the chain
        // built to it alone, the name checked (§5.2)
        for (const auto& t : _settings.dane) {
            if (t.usage != net::dns::tlsa_usage::dane_ta) {
                continue;
            }
            optional<crypto::x509::certificate> anchor;
            for (size_t i = 1; i < chain.size() && !anchor; ++i) {
                if (t.matches(chain[i])) {
                    anchor = chain[i];
                }
            }
            if (!anchor && t.selector == net::dns::tlsa_selector::cert && t.matching == net::dns::tlsa_matching::full) {
                if (auto c = crypto::x509::certificate::parse(span<const byte>(t.data.data(), t.data.size()))) {
                    anchor = *c;
                }
            }
            if (!anchor) {
                continue;
            }
            crypto::x509::certificate_pool roots;
            roots.add(*anchor);
            if (auto v = verify_to(roots)) {
                _result.dane = t;
                _result.verified = true;
                _result.verified_chain = std::move(*v);
                return {};
            }
        }
        // PKIX-TA (0) and PKIX-EE (1): the roots' verification, and the record matched by the chain it built
        bool pkix = false;
        for (const auto& t : _settings.dane) {
            pkix = pkix || t.usage == net::dns::tlsa_usage::pkix_ta || t.usage == net::dns::tlsa_usage::pkix_ee;
        }
        if (pkix) {
            crypto::x509::certificate_pool roots = _settings.roots ? *_settings.roots : crypto::x509::certificate_pool();
            expected<crypto::x509::chain, crypto::error> v = _settings.roots ? verify_to(roots) : [&] {
                crypto::x509::verify_options o;
                for (size_t i = 1; i < chain.size(); ++i) {
                    o.intermediates.add(chain[i]);
                }
                o.dns_name = name;
                o.time = _clock();
                return leaf.verify(o);   // the system's roots
            }();
            if (v) {
                for (const auto& t : _settings.dane) {
                    const bool ee = t.usage == net::dns::tlsa_usage::pkix_ee && t.matches(leaf);
                    bool ta = false;
                    if (t.usage == net::dns::tlsa_usage::pkix_ta) {
                        for (size_t i = 1; i < v->size() && !ta; ++i) {
                            ta = t.matches((*v)[i]);
                        }
                    }
                    if (ee || ta) {
                        _result.dane = t;
                        _result.verified = true;
                        _result.verified_chain = std::move(*v);
                        return {};
                    }
                }
            }
        }
        return unexpected(Alert{AlertDescription::bad_certificate, 0, "DANE: the chain matches none of the TLSA records"});
    }
}
