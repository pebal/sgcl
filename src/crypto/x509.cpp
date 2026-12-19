//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/x509.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/crypto/detail/apple_security.h>
#include <src/crypto/detail/x509_cert_state.h>
#include <src/crypto/detail/x509_verify.h>
#include <src/crypto/x509_state.h>
#include <src/encoding/detail/pem_block.h>
#include <sgcl/async/blocking.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/os.h>
#if SGCL_SIMULATION
#include <src/crypto/x509_test.h>
#include <src/sim/hooks.h>

#include <atomic>
#endif

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::x509 {
    namespace detail {
#if SGCL_SIMULATION
        constinit std::atomic<uint64_t> keychain_reads_in_a_run = {0};
#endif

        namespace {
            // On the thread of a run of sgcl::sim (DESIGN 1585)
            bool in_a_run() noexcept {
#if SGCL_SIMULATION
                return sim::detail::running() && sim::detail::on_world_thread();
#else
                return false;
#endif
            }
        }

        size_t pem_line_at(std::string_view v, size_t from, std::string_view prefix) noexcept {
            for (size_t at = from;;) {
                at = v.find(prefix, at);
                if (at == std::string_view::npos || at == 0 || v[at - 1] == '\n') {
                    return at;
                }
                ++at;
            }
        }
    }

    expected<certificate, error> certificate::parse(span<const byte> der) noexcept {
        // the size before the copy, so that an input of any length costs nothing
        if (der.size() > detail::max_certificate_size) {
            return unexpected<error>(error(errc::malformed, uint64_t(0), string("sgcl::crypto::x509: a certificate larger than 128 KiB")));
        }
        auto d = make_tracked<detail::CertData>();
        detail::CertParser parser{*d, der};
        if (auto r = parser.run(); !r) {
            return unexpected<error>(r.error());
        }
        // copied after the parse: the parse reads the caller's bytes, which a fuzzer gives at their exact size
        const byte* p = der.data();
        d->raw = vector<byte>(p, p + der.size());
        return certificate(tracked_ptr<const detail::CertData>(std::move(d)));
    }

    expected<certificate, error> certificate::from_pem(string_view text) noexcept {
        optional<encoding::pem> found;
        optional<string> first_error;
        detail::walk_pem(text, [&](expected<encoding::pem, encoding::error>& block) noexcept {
            if (!block) {
                if (!first_error) {
                    first_error = block.error().message();
                }
                return false;
            }
            if (block->type() != "CERTIFICATE") {
                return false;
            }
            found = std::move(*block);
            return true;
        });
        if (found) {
            return parse(found->bytes().as_slice());
        }
        std::string why = "sgcl::crypto::x509: no CERTIFICATE block in the PEM text";
        if (first_error) {
            why += " (PEM: " + std::string(first_error->as_string_view()) + ")";
        }
        return unexpected<error>(error(errc::malformed, string(why)));
    }

    auto certificate::raw() const noexcept -> slice<const byte> {
        return _d->raw.as_slice();
    }

    auto certificate::raw_tbs() const noexcept -> slice<const byte> {
        return _d->range(_d->tbs_at, _d->tbs_size);
    }

    auto certificate::raw_issuer() const noexcept -> slice<const byte> {
        return _d->range(_d->issuer_at, _d->issuer_size);
    }

    auto certificate::raw_subject() const noexcept -> slice<const byte> {
        return _d->range(_d->subject_at, _d->subject_size);
    }

    auto certificate::raw_subject_public_key_info() const noexcept -> slice<const byte> {
        return _d->range(_d->spki_at, _d->spki_size);
    }

    int certificate::version() const noexcept {
        return _d->version;
    }

    auto certificate::serial_number() const noexcept -> const vector<byte>& {
        return _d->serial;
    }

    auto certificate::issuer() const noexcept -> const name& {
        return _d->issuer;
    }

    auto certificate::subject() const noexcept -> const name& {
        return _d->subject;
    }

    auto certificate::not_before() const noexcept -> time::datetime {
        return time::datetime::from_unix(_d->not_before, time::zone::utc());
    }

    auto certificate::not_after() const noexcept -> time::datetime {
        return time::datetime::from_unix(_d->not_after, time::zone::utc());
    }

    auto certificate::public_key() const noexcept -> const x509::public_key& {
        return _d->key;
    }

    auto certificate::signature_algorithm() const noexcept -> x509::signature_algorithm {
        return _d->sig_algorithm;
    }

    auto certificate::signature_algorithm_oid() const noexcept -> const string& {
        return _d->sig_algorithm_oid;
    }

    auto certificate::signature() const noexcept -> const vector<byte>& {
        return _d->signature;
    }

    auto certificate::extensions() const noexcept -> const vector<extension>& {
        return _d->extensions;
    }

    bool certificate::has_basic_constraints() const noexcept {
        return _d->basic_constraints_valid;
    }

    bool certificate::is_ca() const noexcept {
        return _d->is_ca;
    }

    auto certificate::max_path_length() const noexcept -> optional<int64_t> {
        if (_d->max_path_len < 0) {
            return nullopt;
        }
        return _d->max_path_len;
    }

    bool certificate::has_key_usage() const noexcept {
        return _d->has_key_usage;
    }

    auto certificate::key_usage() const noexcept -> x509::key_usage {
        return x509::key_usage(_d->key_usage_bits);
    }

    bool certificate::allows(x509::key_usage u) const noexcept {
        return (_d->key_usage_bits & uint16_t(u)) == uint16_t(u);
    }

    auto certificate::ext_key_usages() const noexcept -> const vector<ext_key_usage>& {
        return _d->ext_key_usages;
    }

    auto certificate::unknown_ext_key_usages() const noexcept -> const vector<string>& {
        return _d->unknown_ext_key_usages;
    }

    auto certificate::dns_names() const noexcept -> const vector<string>& {
        return _d->dns_names;
    }

    auto certificate::email_addresses() const noexcept -> const vector<string>& {
        return _d->email_addresses;
    }

    auto certificate::ip_addresses() const noexcept -> const vector<ip_address>& {
        return _d->ip_addresses;
    }

    auto certificate::uris() const noexcept -> const vector<string>& {
        return _d->uris;
    }

    auto certificate::authority_key_id() const noexcept -> const vector<byte>& {
        return _d->authority_key_id;
    }

    auto certificate::subject_key_id() const noexcept -> const vector<byte>& {
        return _d->subject_key_id;
    }

    bool certificate::has_name_constraints() const noexcept {
        return _d->has_name_constraints;
    }

    auto certificate::permitted_dns_domains() const noexcept -> const vector<string>& {
        return _d->permitted_dns;
    }

    auto certificate::excluded_dns_domains() const noexcept -> const vector<string>& {
        return _d->excluded_dns;
    }

    auto certificate::permitted_ip_ranges() const noexcept -> const vector<ip_range>& {
        return _d->permitted_ip;
    }

    auto certificate::excluded_ip_ranges() const noexcept -> const vector<ip_range>& {
        return _d->excluded_ip;
    }

    auto certificate::permitted_email_addresses() const noexcept -> const vector<string>& {
        return _d->permitted_email;
    }

    auto certificate::excluded_email_addresses() const noexcept -> const vector<string>& {
        return _d->excluded_email;
    }

    auto certificate::permitted_uri_domains() const noexcept -> const vector<string>& {
        return _d->permitted_uri;
    }

    auto certificate::excluded_uri_domains() const noexcept -> const vector<string>& {
        return _d->excluded_uri;
    }

    auto certificate::policies() const noexcept -> const vector<string>& {
        return _d->policies;
    }

    auto certificate::ocsp_servers() const noexcept -> const vector<string>& {
        return _d->ocsp_servers;
    }

    auto certificate::issuing_certificate_urls() const noexcept -> const vector<string>& {
        return _d->issuing_certificate_urls;
    }

    auto certificate::crl_distribution_points() const noexcept -> const vector<string>& {
        return _d->crl_distribution_points;
    }

    bool certificate::must_staple() const noexcept {
        return _d->must_staple;
    }

    auto certificate::unhandled_critical_extensions() const noexcept -> const vector<string>& {
        return _d->unhandled_critical;
    }

    auto certificate::verify_hostname(string_view host) const noexcept -> expected<void, error> {
        return detail::check_hostname(*_d, host);
    }

    auto certificate::verify_ip(span<const byte> ip) const -> expected<void, error> {
        return detail::check_ip(*_d, detail::address_of(ip));
    }

    certificate_pool::certificate_pool() noexcept
    : _d(make_tracked<detail::PoolData>()) {
    }

    void certificate_pool::add(const certificate& c) noexcept {
        _d->add(c, detail::CertSum(sha256::of(c.raw())));
    }

    size_t certificate_pool::append_pem(string_view text) noexcept {
        return detail::append_pem(*this, text);
    }

    size_t certificate_pool::size() const noexcept {
        return _d->certs.size();
    }

    bool certificate_pool::empty() const noexcept {
        return _d->certs.empty();
    }

    auto certificate_pool::certificates() const noexcept -> const vector<certificate>& {
        return _d->certs;
    }

    bool certificate_pool::contains(const certificate& c) const noexcept {
        return _d->has(detail::CertSum(sha256::of(c.raw())));
    }

    certificate_pool certificate_pool::clone() const noexcept {
        certificate_pool p;
        p._d->certs = _d->certs;
        p._d->sums = _d->sums;
        p._d->next_of_subject = _d->next_of_subject;
        p._d->by_subject = _d->by_subject;
        p._d->by_sum = _d->by_sum;
        return p;
    }

    namespace detail {
        namespace {
            SGCL_INLINE_HOT size_t subject_hash(const CertData& d) noexcept {
                return size_t(sgcl::detail::hash_bytes(d.bytes_at(d.subject_at), d.subject_size));
            }

            SGCL_INLINE_HOT size_t sum_hash(const CertSum& s) noexcept {
                return size_t(sgcl::detail::hash_bytes(s.bytes.data(), s.bytes.size()));
            }
        }

        bool PoolData::has(const CertSum& sum) const noexcept {
            if (by_sum.empty()) {
                return false;
            }
            const size_t mask = by_sum.size() - 1;
            for (size_t k = sum_hash(sum) & mask;; k = (k + 1) & mask) {
                const uint32_t e = by_sum[k];
                if (e == 0) {
                    return false;
                }
                if (sums[e - 1] == sum) {
                    return true;
                }
            }
        }

        void PoolData::of_subject(const unsigned char* subject, size_t size, std::vector<uint32_t>& out) const noexcept {
            if (by_subject.empty()) {
                return;
            }
            const size_t mask = by_subject.size() - 1;
            for (size_t k = size_t(sgcl::detail::hash_bytes(subject, size)) & mask;; k = (k + 1) & mask) {
                const SubjectSlot e = by_subject[k];
                if (e.first == 0) {
                    return;
                }
                const CertData& d = PoolAccess::data(certs[e.first - 1]);
                if (d.subject_size == size && std::memcmp(d.bytes_at(d.subject_at), subject, size) == 0) {
                    for (uint32_t i = e.first; i != 0; i = next_of_subject[i - 1]) {
                        out.push_back(i - 1);
                    }
                    return;
                }
            }
        }

        void PoolData::_put(uint32_t i) noexcept {
            const size_t mask = by_subject.size() - 1;
            const CertData& d = PoolAccess::data(certs[i]);
            next_of_subject[i] = 0;
            for (size_t k = subject_hash(d) & mask;; k = (k + 1) & mask) {
                SubjectSlot& e = by_subject[k];
                if (e.first == 0) {
                    e = SubjectSlot{i + 1, i + 1};
                    break;
                }
                const CertData& f = PoolAccess::data(certs[e.first - 1]);
                if (f.subject_size == d.subject_size && std::memcmp(f.bytes_at(f.subject_at), d.bytes_at(d.subject_at), d.subject_size) == 0) {
                    next_of_subject[e.last - 1] = i + 1;
                    e.last = i + 1;
                    break;
                }
            }
            size_t k = sum_hash(sums[i]) & mask;
            while (by_sum[k] != 0) {
                k = (k + 1) & mask;
            }
            by_sum[k] = i + 1;
        }

        void PoolData::_rebuild(size_t cap) {
            by_subject.assign(cap, SubjectSlot{0, 0});
            by_sum.assign(cap, 0);
            for (size_t i = 0; i < certs.size(); ++i) {
                _put(uint32_t(i));
            }
        }

        bool PoolData::add(const certificate& c, const CertSum& sum) {
            if (has(sum)) {
                return false;
            }
            certs.push_back(c);
            sums.push_back(sum);
            next_of_subject.push_back(0);
            if (certs.size() * 2 > by_sum.size()) {
                _rebuild(by_sum.empty() ? 16 : by_sum.size() * 2);   // every position again, in the order added
            } else {
                _put(uint32_t(certs.size() - 1));
            }
            return true;
        }
    }

    namespace detail {
        size_t append_pem(certificate_pool& pool, std::string_view text) noexcept {
            // block by block as walk_pem walks them, so that one broken
            // block leaves the others; each read over the text's view (the
            // block's lines, as pem::parse of them would read) and its DER
            // decoded into one scratch buffer the certificate copies from:
            // no managed string or buffer of a block (memory survey K5)
            std::vector<uint8_t> der;
            encoding::detail::PemHeaders headers;
            auto room = [](void* context, size_t n) noexcept -> uint8_t* {
                auto& b = *static_cast<std::vector<uint8_t>*>(context);
                if (b.size() < n) {
                    b.resize(n);
                }
                return b.data();
            };
            size_t n = 0;
            size_t from = 0;
            while (from < text.size()) {
                size_t begin = pem_line_at(text, from, "-----BEGIN ");
                if (begin == std::string_view::npos) {
                    break;
                }
                size_t after_begin = text.find('\n', begin);
                after_begin = after_begin == std::string_view::npos ? text.size() : after_begin + 1;
                size_t end = pem_line_at(text, after_begin, "-----END ");
                if (end == std::string_view::npos) {
                    break;   // no block from here on has an END
                }
                size_t stop = text.find('\n', end);
                stop = stop == std::string_view::npos ? text.size() : stop + 1;
                headers.clear();
                auto block = encoding::detail::pem_block(text.substr(begin, stop - begin), 0, headers, room, &der);
                from = block ? stop : after_begin;
                if (!block || !block->found || block->label != "CERTIFICATE" || !headers.empty()) {
                    continue;
                }
                auto bytes = span<const byte>(reinterpret_cast<const byte*>(der.data()), block->size);
                if (auto c = certificate::parse(bytes)) {
                    pool.add(*c);
                    ++n;
                }
            }
            return n;
        }

#if (defined(__APPLE__))
        bool load_keychain_roots(certificate_pool& pool, const apple::KeychainCalls& calls) {
#if SGCL_SIMULATION
            if (in_a_run()) {
                keychain_reads_in_a_run.fetch_add(1, std::memory_order_relaxed);   // counted for the tests (src/crypto/x509_test.h)
            }
#endif
            apple::Owned anchors;
            if (calls.copy_anchors(anchors.out()) != 0 || !anchors.get()) {
                return false;
            }
            KeychainDecisions decided;
            for (uint32_t domain : {apple::DomainAdmin, apple::DomainUser}) {
                apple::Owned certs;
                if (calls.copy_certificates(domain, certs.out()) != 0 || !certs.get()) {
                    continue;   // errSecNoTrustSettings: none in the domain
                }
                const apple::Index n = apple::array_count(certs.get());
                for (apple::Index i = 0; i < n; ++i) {
                    apple::Ref c = apple::array_value(certs.get(), i);
                    int d = apple::trust_decision(calls, c, domain);
                    if (d == 0) {
                        continue;
                    }
                    apple::with_der(calls, c, [&](const uint8_t* p, size_t size) {
                        decided[std::string(reinterpret_cast<const char*>(p), size)] = d;
                    });
                }
            }
            auto add = [&](const uint8_t* p, size_t size) {
                if (auto c = certificate::parse(span<const byte>(reinterpret_cast<const byte*>(p), size))) {
                    pool.add(*c);
                }
            };
            const apple::Index n = apple::array_count(anchors.get());
            for (apple::Index i = 0; i < n; ++i) {
                apple::with_der(calls, apple::array_value(anchors.get(), i), [&](const uint8_t* p, size_t size) {
                    auto it = decided.find(std::string(reinterpret_cast<const char*>(p), size));
                    if (it == decided.end() || it->second > 0) {
                        add(p, size);
                    }
                });
            }
            for (auto& [der, d] : decided) {
                if (d > 0) {
                    add(reinterpret_cast<const uint8_t*>(der.data()), der.size());
                }
            }
            return !pool.empty();
        }
#endif

        void load_root_files(certificate_pool& pool, bool from_env) {
            bool found = false;
            if (auto f = io::getenv(string("SSL_CERT_FILE")); from_env && f && !f->empty()) {
                load_pem_file(pool, *f, found);
            } else {
                static constexpr const char* files[] = {
                    "/etc/ssl/certs/ca-certificates.crt",
                    "/etc/pki/tls/certs/ca-bundle.crt",
                    "/etc/ssl/ca-bundle.pem",
                    "/etc/pki/tls/cacert.pem",
                    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                    "/etc/ssl/cert.pem"};
                for (auto f : files) {
                    load_pem_file(pool, string(f), found);
                    if (found) {
                        break;
                    }
                }
            }
            if (pool.empty()) {
                std::vector<std::string> dirs;
                if (auto d = io::getenv(string("SSL_CERT_DIR")); from_env && d && !d->empty()) {
                    std::string all(d->as_string_view());
                    for (size_t i = 0; i <= all.size();) {
                        size_t j = all.find(':', i);
                        j = j == std::string::npos ? all.size() : j;
                        if (j > i) {
                            dirs.push_back(all.substr(i, j - i));
                        }
                        i = j + 1;
                    }
                } else {
                    dirs = {"/etc/ssl/certs", "/etc/pki/tls/certs"};
                }
                for (auto& dir : dirs) {
                    auto entries = io::read_dir(string(dir));
                    if (!entries) {
                        continue;
                    }
                    for (auto& e : *entries) {
                        if (!e.is_directory()) {
                            load_pem_file(pool, e.path, found);
                        }
                    }
                }
            }
        }

        namespace {
            // The roots of a run's machine, on the run's thread (DESIGN 1585):
            // its files read at each call through io, which reads the machine's
            // environment and disk there (SSL_CERT_FILE and SSL_CERT_DIR, else
            // the bundles and the directories of the file form); never the
            // Keychain of the host and the trust settings of its account, and
            // never the process's load, which keeps nothing of a run's
            SGCL_NOINLINE expected<certificate_pool, error> machine_roots() {
                certificate_pool pool;
                auto set = [](const char* name) {
                    auto v = io::getenv(string(name));
                    return v && !v->empty();
                };
                load_root_files(pool, set("SSL_CERT_FILE") || set("SSL_CERT_DIR"));
                if (pool.empty()) {
                    return unexpected<error>(error(errc::unsupported, string("sgcl::crypto::x509: no system root certificates on the run's machine: "
                                                                             "SSL_CERT_FILE, the bundles of /etc/ssl and /etc/pki, SSL_CERT_DIR "
                                                                             "of its environment and its disk hold none")));
                }
                return pool;
            }

            // A verification against the run's machine's roots (machine_roots)
            SGCL_NOINLINE expected<x509::chain, error> verify_on_the_machine(const certificate& c, const verify_options& o) {
                auto roots = machine_roots();
                if (!roots) {
                    return unexpected<error>(roots.error());
                }
                int64_t now = o.time ? o.time->unix_seconds() : time::now().unix_seconds();
                ChainBuilder b(o, PoolAccess::data(*roots), PoolAccess::data(o.intermediates), now);
                return b.run(c);
            }
        }

        SystemRoots* load_system_roots() {
            auto* s = new SystemRoots();
            certificate_pool pool;
            auto set = [](const char* name) {
                auto v = io::getenv(string(name));
                return v && !v->empty();
            };
            const bool from_env = set("SSL_CERT_FILE") || set("SSL_CERT_DIR");
            bool done = false;
#if defined(__APPLE__)
            if (!from_env) {
                done = load_keychain_roots(pool);
            }
#endif
            if (!done) {
                load_root_files(pool, from_env);
            }
            if (pool.empty()) {
                s->error = "no system root certificates: the Keychain, SSL_CERT_FILE, the bundles of /etc/ssl and /etc/pki, SSL_CERT_DIR hold none";
            }
            s->pool = PoolAccess::ptr(pool);
            return s;
        }

        auto ChainBuilder::run(const certificate& leaf) -> expected<x509::chain, error> {
            const CertData& c = PoolAccess::data(leaf);
            if (auto r = check_critical(c); !r) {
                return unexpected<error>(r.error());
            }
            if (auto r = check_time(c, _now); !r) {
                return unexpected<error>(r.error());
            }
            if (!_o.dns_name.empty()) {
                if (auto r = check_hostname(c, _o.dns_name.as_string_view()); !r) {
                    return unexpected<error>(r.error());
                }
            }
            if (_o.ip.size() != 0) {
                if (auto r = check_ip(c, address_of(_o.ip)); !r) {
                    return unexpected<error>(r.error());
                }
            }
            _chain.push_back(leaf);
            _data.push_back(&c);
            auto sum = sha256::of(leaf.raw());
            if (_roots.has(CertSum(sum))) {
                if (auto r = _complete(); !r) {
                    return unexpected<error>(r.error());
                }
                x509::chain one;
                one.push_back(leaf);
                return one;
            }
            auto r = _build();
            if (_found) {
                return _result;
            }
            if (_final) {
                return unexpected<error>(*_final);
            }
            return unexpected<error>(r.error());
        }

        void ChainBuilder::_parents(const PoolData& pool, const CertData& child, std::vector<uint32_t>& out) noexcept {
            out.clear();
            std::vector<uint32_t> same;
            pool.of_subject(child.bytes_at(child.issuer_at), child.issuer_size, same);
            for (int pass = 0; pass < 3; ++pass) {
                for (uint32_t i : same) {
                    const CertData& p = PoolAccess::data(pool.certs[i]);
                    bool match = p.subject_key_id == child.authority_key_id;
                    bool one = p.subject_key_id.empty() != child.authority_key_id.empty();
                    int kind = match ? 0 : one ? 1 : 2;
                    if (kind == pass) {
                        out.push_back(i);
                    }
                }
            }
        }

        auto ChainBuilder::_build() noexcept -> expected<void, error> {
            const CertData& child = *_data.back();
            optional<error> passed;      // the first failure of a parent whose signature over child verified
            optional<error> unverified;  // the first parent whose signature did not verify (or could not be checked)
            std::vector<uint32_t> list;
            for (int kind = 0; kind < 2; ++kind) {
                const PoolData& pool = kind == 0 ? _roots : _inter;
                _parents(pool, child, list);
                for (uint32_t i : list) {
                    if (++_checks > max_signature_checks) {
                        return unexpected<error>(reject(reason::too_many_intermediates, "more than a hundred signatures tried while building the chain"));
                    }
                    const certificate& cand = pool.certs[i];
                    const CertData& p = PoolAccess::data(cand);
                    if (already_in_chain(p, _data)) {
                        continue;
                    }
                    if (auto s = check_signature(child, p); !s) {
                        if (!unverified) {
                            unverified = s.error();
                        }
                        continue;
                    }
                    auto r = _consider(cand, p, kind == 0);
                    if (_found) {
                        return {};
                    }
                    if (!r && r.error().reason() == reason::too_many_intermediates && _checks > max_signature_checks) {
                        return r;
                    }
                    if (!r && !passed) {
                        passed = r.error();
                    }
                }
            }
            // a parent that signed the child says more than one that did
            // not: under a root's old key and its new one of the same
            // name, the old one is tried first and fails its signature,
            // while the path through the new one fails for its own reason
            if (passed) {
                return unexpected<error>(*passed);
            }
            if (unverified) {
                return unexpected<error>(*unverified);
            }
            return unexpected<error>(reject(reason::unknown_authority, "the certificate " + describe(child) + " is signed by an unknown authority"));
        }

        auto ChainBuilder::_consider(const certificate& cand, const CertData& p, bool root) noexcept -> expected<void, error> {
            if (auto r = check_critical(p); !r) {
                return r;
            }
            if (auto r = check_time(p, _now); !r) {
                return r;
            }
            if (!root && (!p.basic_constraints_valid || !p.is_ca)) {
                return unexpected<error>(reject(reason::not_a_ca, "the intermediate " + describe(p) + " is not a CA (basicConstraints)"));
            }
            // the intermediates below the candidate that count (RFC 5280
            // §4.2.1.9, §6.1.4 (l)): a self-issued one, as a key's
            // rollover makes, does not; Go counts it
            size_t intermediates = 0;
            for (size_t i = 1; i < _data.size(); ++i) {
                intermediates += self_issued(*_data[i]) ? 0 : 1;
            }
            if (p.basic_constraints_valid && p.max_path_len >= 0 && int64_t(intermediates) > p.max_path_len) {
                return unexpected<error>(reject(reason::path_length, "the path length constraint of " + describe(p) + " is exceeded"));
            }
            if (!root && _data.size() > max_intermediates) {
                return unexpected<error>(reject(reason::too_many_intermediates, "a chain of more than ten intermediates"));
            }
            _chain.push_back(cand);
            _data.push_back(&p);
            expected<void, error> r;
            if (root) {
                r = _complete();
                if (r) {
                    _found = true;
                    _result = x509::chain();
                    for (auto& c : _chain) {
                        _result.push_back(c);
                    }
                } else if (r.error().reason() == reason::name_constraints || r.error().reason() == reason::too_many_constraints) {
                    _final = r.error();
                } else if (!_final) {
                    _final = r.error();
                }
            } else {
                r = _build();
            }
            _chain.pop_back();
            _data.pop_back();
            return r;
        }
    }

    expected<x509::chain, error> certificate::verify(const verify_options& o) const {
        const detail::PoolData* roots;
        if (o.roots) {
            roots = &detail::PoolAccess::data(*o.roots);
        } else {
            if (detail::in_a_run()) [[unlikely]] {
                return detail::verify_on_the_machine(*this, o);
            }
            const auto& s = detail::system_roots();
            if (!s.error.empty()) {
                return unexpected<error>(error(errc::unsupported, string("sgcl::crypto::x509: " + s.error)));
            }
            roots = s.pool.ptr().get();
        }
        int64_t now = o.time ? o.time->unix_seconds() : time::now().unix_seconds();
        detail::ChainBuilder b(o, *roots, detail::PoolAccess::data(o.intermediates), now);
        return b.run(*this);
    }
}

namespace sgcl::inline v1::crypto::x509 {
    bool operator==(const certificate& a, const certificate& b) noexcept {
        return a._d == b._d || a._d->raw == b._d->raw;
    }
}

namespace sgcl::inline v1::crypto::x509 {
    expected<void, error> certificate::check_signature_from(const certificate& parent) const noexcept {
        return detail::check_signature(*_d, *parent._d);
    }

    expected<certificate_pool, error> certificate_pool::system() {
        if (detail::in_a_run()) [[unlikely]] {
            return detail::machine_roots();
        }
        const auto& s = detail::system_roots();
        if (!s.error.empty()) {
            return unexpected<error>(error(errc::unsupported, string("sgcl::crypto::x509: " + s.error)));
        }
        return detail::PoolAccess::make(s.pool.ptr()).clone();
    }

    async::task<expected<certificate_pool, error>> certificate_pool::async_system() noexcept {
        co_return co_await async::spawn_blocking([] { return system(); });
    }

    expected<certificate_pool, io::error> certificate_pool::from_file(string_view path) {
        auto bytes = io::read_file(path);
        if (!bytes) {
            return unexpected<io::error>(bytes.error());
        }
        // the PEM walked where it was read: no copy of the file
        certificate_pool pool;
        detail::append_pem(pool, std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
        return pool;
    }

    async::task<expected<certificate_pool, io::error>> certificate_pool::async_from_file(string path) noexcept {   // by value: a task is lazy
        co_return co_await async::spawn_blocking([path] { return from_file(path); });
    }
}

namespace sgcl::inline v1::crypto::x509 {
    expected<x509::chain, error> certificate::verify() const {
        return verify(verify_options{});
    }
}
