//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/keys.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/keys.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/ssh/detail/wire.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/crypto/error.h>
#include <sgcl/io/file.h>
#include <src/net/ssh/detail/keys.h>
#include <sgcl/crypto/read_secret.h>
#include <src/net/ssh/keys_state.h>
#include <charconv>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/stat.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        public_key plain_of(const KeyMaterial& m) {
            Bytes b;
            Writer w(b);
            write_plain(w, m);
            return PublicKeyAccess::make(b.data(), b.size());
        }

        bool glob(std::string_view p, std::string_view s) noexcept {
            size_t pi = 0, si = 0, star = std::string_view::npos, mark = 0;
            while (si < s.size()) {
                if (pi < p.size() && (p[pi] == '?' || lower(p[pi]) == lower(s[si]))) {
                    ++pi;
                    ++si;
                } else if (pi < p.size() && p[pi] == '*') {
                    star = pi++;
                    mark = si;
                } else if (star != std::string_view::npos) {
                    pi = star + 1;
                    si = ++mark;
                } else {
                    return false;
                }
            }
            while (pi < p.size() && p[pi] == '*') {
                ++pi;
            }
            return pi == p.size();
        }

        bool critical_options_known(const certificate& c) noexcept {
            if (c.type != certificate_type::user) {
                return c.critical_options.empty();
            }
            bool command = false, source = false;
            for (const auto& o : c.critical_options) {
                const std::string_view name = o.first.as_string_view();
                bool* seen = name == "force-command" ? &command : name == "source-address" ? &source : nullptr;
                if (!seen || *seen) {
                    return false;
                }
                *seen = true;
            }
            return true;
        }

        bool source_address_allows(std::string_view list, const ip_address& from) noexcept {
            const ip_address a = from.unmap();
            if (!a.is_valid() || list.empty()) {
                return false;
            }
            bool found = false;
            size_t at = 0;
            for (;;) {
                const size_t comma = list.find(',', at);
                const std::string_view item = list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
                if (item.find('/') != std::string_view::npos) {
                    auto n = ip_network::parse(string(item));
                    if (!n) {
                        return false;
                    }
                    found |= n->contains(a);
                } else {
                    auto x = ip_address::parse(string(item));
                    if (!x || x->has_zone()) {
                        return false;
                    }
                    found |= *x == a;
                }
                if (comma == std::string_view::npos) {
                    return found;
                }
                at = comma + 1;
            }
        }

        bool user_certificate_usable(const certificate& c, uint64_t now, const ip_address& from) noexcept {
            if (c.type != certificate_type::user || now < c.valid_after || now >= c.valid_before || c.principals.empty() || !critical_options_known(c)) {
                return false;
            }
            for (const auto& o : c.critical_options) {
                if (o.first.as_string_view() == "source-address" && !source_address_allows(o.second.as_string_view(), from)) {
                    return false;
                }
            }
            return true;
        }

        uint8_t certificate_permits(const certificate& c) noexcept {
            uint8_t p = 0;
            for (const auto& e : c.extensions) {
                const std::string_view name = e.first.as_string_view();
                p |= name == "permit-pty" ? PermitPty
                   : name == "permit-port-forwarding" ? PermitPortForwarding
                   : name == "permit-agent-forwarding" ? PermitAgentForwarding
                   : name == "permit-X11-forwarding" ? PermitX11Forwarding
                   : 0;
            }
            return p;
        }

        string forced_command_of(const certificate& c) noexcept {
            for (const auto& o : c.critical_options) {
                if (o.first.as_string_view() == "force-command") {
                    return o.second;
                }
            }
            return string();
        }
    }

    optional<certificate> public_key::certificate() const noexcept {
        detail::ParsedKey pk;
        if (!_parse(pk) || !pk.cert || !detail::cert_signature_ok(_data(), pk)) {
            return nullopt;
        }
        ssh::certificate c;
        c.key = detail::plain_of(pk.key);
        c.type = certificate_type(pk.c.type);
        c.serial = pk.c.serial;
        c.key_id = string(detail::printable(pk.c.key_id.view()));
        for (auto p : detail::strings_of(pk.c.principals)) {
            c.principals.push_back(string(p));
        }
        c.valid_after = pk.c.valid_after;
        c.valid_before = pk.c.valid_before;
        std::vector<std::pair<std::string_view, std::string_view>> opts;
        if (!detail::options_of(pk.c.critical_options, opts)) {
            return nullopt;
        }
        for (auto& [n, v] : opts) {
            c.critical_options.push_back(pair<string, string>(string(n), string(v)));
        }
        opts.clear();
        if (!detail::options_of(pk.c.extensions, opts)) {
            return nullopt;
        }
        for (auto& [n, v] : opts) {
            c.extensions.push_back(pair<string, string>(string(n), string(v)));
        }
        c.signature_key = detail::PublicKeyAccess::make(pk.c.signature_key.p, pk.c.signature_key.n);
        return c;
    }

    bool public_key::certified_for(string_view user, const public_key& authority) const noexcept {
        auto c = certificate();
        if (!c || !(c->signature_key == authority) || c->type != certificate_type::user || !detail::critical_options_known(*c)) {
            return false;
        }
#if SGCL_SIMULATION
        const auto now = uint64_t(sim::detail::wall_now_ns() / 1000000000);   // the run's wall clock
#else
        const auto now = uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
#endif
        if (now < c->valid_after || now >= c->valid_before) {
            return false;
        }
        for (const auto& p : c->principals) {
            if (p == user) {
                return true;
            }
        }
        return false;
    }

    namespace detail {
        // "bcrypt_pbkdf of <rounds> rounds, more than the 1024 read here",
        // the numbers written into a buffer of the frame
        SGCL_NOINLINE static io::error rounds_error(uint32_t rounds, std::string_view path) noexcept {
            char text[96];
            constexpr std::string_view head = "bcrypt_pbkdf of ", mid = " rounds, more than the ", tail = " read here";
            char* p = text;
            auto put = [&](std::string_view s) {
                sgcl::detail::copy_bytes(p, s.data(), s.size());
                p += s.size();
            };
            put(head);
            p = std::to_chars(p, text + sizeof text, rounds).ptr;
            put(mid);
            p = std::to_chars(p, text + sizeof text, MaxBcryptRounds).ptr;
            put(tail);
            return key_error(crypto::errc::unsupported, std::string_view(text, size_t(p - text)), string(path));   // the path copied on the failure path
        }

        io::error key_file_error(KeyFileError e, std::string_view path, uint32_t rounds) noexcept {
            switch (e) {
                case KeyFileError::unsupported:
                    if (rounds > MaxBcryptRounds) {
                        return rounds_error(rounds, path);
                    }
                    return key_error(crypto::errc::unsupported, "a key of a form, cipher or type not read here", string(path));
                case KeyFileError::passphrase: return key_error(crypto::errc::authentication, "encrypted: no passphrase, or a wrong one", string(path));
                default: return key_error(crypto::errc::malformed, "not a private key of OpenSSH's or PEM's forms", string(path));
            }
        }
    }

    private_key private_key::generate(key_type type, size_t rsa_bits) {
        auto s = make_tracked<detail::PrivateKeyState>();
        s->key = std::make_unique<detail::KeyPair>();
        detail::KeyPair& k = *s->key;
        k.kind = detail::KeyKind(uint8_t(type));
        switch (type) {
            case key_type::ed25519: k.ed25519.emplace(crypto::ed25519::private_key::generate()); break;
            case key_type::ecdsa_p256: k.p256.emplace(crypto::p256::private_key::generate()); break;
            case key_type::ecdsa_p384: k.p384.emplace(crypto::p384::private_key::generate()); break;
            case key_type::ecdsa_p521: k.p521.emplace(crypto::p521::private_key::generate()); break;
            case key_type::rsa: k.rsa.emplace(crypto::rsa::private_key::generate(rsa_bits)); break;
        }
        k.make_public();
        return private_key(std::move(s));
    }

    namespace {
        // A pair of a clone of the program's key, in the slot of its kind,
        // its public blob made
        template<class K>
        tracked_ptr<detail::PrivateKeyState> pair_of(const K& key, optional<K> detail::KeyPair::*slot, detail::KeyKind kind, std::string_view comment) {
            auto s = make_tracked<detail::PrivateKeyState>();
            s->key = std::make_unique<detail::KeyPair>();
            detail::KeyPair& k = *s->key;
            k.kind = kind;
            (k.*slot).emplace(key.clone());
            k.comment = std::string(comment);
            k.make_public();
            return s;
        }
    }

    private_key private_key::_from_key(const crypto::ed25519::private_key& key, string_view comment) {
        return private_key(pair_of(key, &detail::KeyPair::ed25519, detail::KeyKind::ed25519, comment));
    }

    private_key private_key::_from_key(const crypto::p256::private_key& key, string_view comment) {
        return private_key(pair_of(key, &detail::KeyPair::p256, detail::KeyKind::ecdsa_p256, comment));
    }

    private_key private_key::_from_key(const crypto::p384::private_key& key, string_view comment) {
        return private_key(pair_of(key, &detail::KeyPair::p384, detail::KeyKind::ecdsa_p384, comment));
    }

    private_key private_key::_from_key(const crypto::p521::private_key& key, string_view comment) {
        return private_key(pair_of(key, &detail::KeyPair::p521, detail::KeyKind::ecdsa_p521, comment));
    }

    private_key private_key::_from_key(const crypto::rsa::private_key& key, string_view comment) {
        return private_key(pair_of(key, &detail::KeyPair::rsa, detail::KeyKind::rsa, comment));
    }

    auto private_key::public_key() const -> ssh::public_key {
        const detail::KeyPair& k = detail::PrivateKeyAccess::key(*this);
        return detail::PublicKeyAccess::make(k.public_blob.data(), k.public_blob.size()).with_comment(string(k.comment));
    }

    auto private_key::type() const -> key_type {
        return detail::public_type(detail::PrivateKeyAccess::key(*this).kind);
    }

    auto private_key::comment() const -> string {
        return string(detail::PrivateKeyAccess::key(*this).comment);
    }

    private_key private_key::with_comment(string_view comment) const {
        io::detail::held(_s, "net::ssh::private_key");   // an empty key: its logic_error at the call (DESIGN 1100), then the use of an open one
        const crypto::detail::KeyUse<const detail::PrivateKeyState> use(*_s);
        if (!use) {
            throw std::logic_error("sgcl::net::ssh::private_key::with_comment: the key is closed");
        }
        const detail::KeyPair& from = *_s->key;
        auto s = make_tracked<detail::PrivateKeyState>();
        s->key = std::make_unique<detail::KeyPair>();
        detail::KeyPair& k = *s->key;
        k.kind = from.kind;
        if (from.ed25519) {
            k.ed25519.emplace(from.ed25519->clone());
        }
        if (from.p256) {
            k.p256.emplace(from.p256->clone());
        }
        if (from.p384) {
            k.p384.emplace(from.p384->clone());
        }
        if (from.p521) {
            k.p521.emplace(from.p521->clone());
        }
        if (from.rsa) {
            k.rsa.emplace(from.rsa->clone());
        }
        k.public_blob = from.public_blob;
        k.comment.assign(comment);
        return private_key(std::move(s));
    }

    namespace detail {
        namespace {
            // The file's text under a use of the key: false when it is closed
            bool openssh_text(const PrivateKeyState& st, string_view passphrase, crypto::secret_bytes& out) noexcept {
                const crypto::detail::KeyUse<const PrivateKeyState> use(st);
                if (!use) {
                    return false;
                }
                SecretBuffer text;
                write_openssh(*st.key, passphrase, text);
                out = crypto::secret_bytes(text.b.size());
                if (!text.b.empty()) {
                    sgcl::detail::copy_bytes(out.as_span().data(), text.b.data(), text.b.size());
                }
                return true;
            }
        }
    }

    auto private_key::to_openssh(string_view passphrase) const -> crypto::secret_text {
        io::detail::held(_s, "net::ssh::private_key");   // an empty key: its logic_error at the call (DESIGN 1100), then the use of an open one
        crypto::secret_bytes out;
        if (!detail::openssh_text(*_s, passphrase, out)) {
            throw std::logic_error("sgcl::net::ssh::private_key::to_openssh: the key is closed");
        }
        return crypto::secret_text(std::move(out));   // the file's text, its bytes taken over (no copy)
    }

    auto private_key::save(string_view path, string_view passphrase) const -> expected<void, io::error> {
        io::detail::held(_s, "net::ssh::private_key");   // an empty key: its logic_error at the call (DESIGN 1100), then the use of an open one
        crypto::secret_bytes text;
        if (!detail::openssh_text(*_s, passphrase, text)) {
            return unexpected(detail::key_closed_error("ssh save"));
        }
        auto f = io::open(string(path), io::open_flags::write | io::open_flags::create | io::open_flags::truncate, io::permissions(0600));   // the path copied beside the open (DESIGN 962 Q4): the file keeps it while it is open
        if (!f) {
            return unexpected(f.error());
        }
        (void)::fchmod(f->fd(), 0600);   // a file that was there keeps its mode otherwise
        auto w = f->write(span<const byte>(text));
        if (!w) {
            (void)f->close();
            return unexpected(w.error());
        }
        return f->close();
    }

    auto private_key::sign(span<const byte> data) const -> vector<byte> {
        io::detail::held(_s, "net::ssh::private_key");   // an empty key: its logic_error at the call (DESIGN 1100), then the use of an open one
        const crypto::detail::KeyUse<const detail::PrivateKeyState> use(*_s);
        if (!use) {
            throw std::logic_error("sgcl::net::ssh::private_key::sign: the key is closed");
        }
        const detail::KeyPair& k = *_s->key;
        auto b = k.sign(k.default_alg(), reinterpret_cast<const uint8_t*>(data.data()), data.size());
        vector<byte> out(b.size());
        sgcl::detail::copy_bytes(out.data(), b.data(), b.size());
        return out;
    }

    expected<private_key, io::error> private_key::_parse(span<const byte> text, string_view passphrase, string_view path) noexcept {
        auto s = make_tracked<detail::PrivateKeyState>();
        s->key = std::make_unique<detail::KeyPair>();
        uint32_t rounds = 0;
        auto e = detail::read_key_file(text, passphrase, *s->key, rounds);
        if (e != detail::KeyFileError::none) {
            return unexpected(detail::key_file_error(e, path, rounds));
        }
        return private_key(std::move(s));
    }

    void private_key::close() noexcept {
        if (_s) {
            crypto::detail::close_keys(*sgcl::detail::nonnull(_s));
        }
    }

    namespace detail {
        const KeyPair& PrivateKeyAccess::key(const private_key& k) {
            return *io::detail::held(k._s, "net::ssh::private_key")->key;
        }

        const PrivateKeyState& PrivateKeyAccess::state(const private_key& k) noexcept {
            return *k._s;
        }
    }
}

namespace sgcl::inline v1::net::ssh {
    expected<public_key, io::error> public_key::parse(string_view text) noexcept {
        detail::Bytes blob;
        std::string comment;
        std::string_view type;
        if (!detail::parse_public_line(text, blob, comment, type)) {
            return unexpected(detail::key_error(crypto::errc::malformed, "not a public key line (type, base64, comment)"));
        }
        public_key k;
        k._blob = string(std::string_view(reinterpret_cast<const char*>(blob.data()), blob.size()));
        k._comment = string(comment);
        return k;
    }

    public_key::public_key(string_view text) {
        auto r = parse(text);
        if (!r) {
            throw std::invalid_argument(std::string(r.error().message().as_string_view()));
        }
        *this = std::move(*r);
    }

    expected<public_key, io::error> public_key::from_bytes(span<const byte> blob) noexcept {
        detail::ParsedKey pk;
        if (!detail::parse_key(reinterpret_cast<const uint8_t*>(blob.data()), blob.size(), pk)) {
            return unexpected(detail::key_error(crypto::errc::malformed, "not a public key blob"));
        }
        public_key k;
        k._blob = string(std::string_view(reinterpret_cast<const char*>(blob.data()), blob.size()));
        return k;
    }

    auto public_key::type() const noexcept -> ssh::key_type {
        detail::ParsedKey pk;
        _parse(pk);
        return detail::public_type(pk.key.kind);
    }

    auto public_key::type_name() const noexcept -> string {
        detail::Reader r(_data(), _blob.size());
        return string(r.string().view());
    }

    auto public_key::bytes() const noexcept -> vector<byte> {
        vector<byte> out(_blob.size());
        if (!_blob.empty()) {
            sgcl::detail::copy_bytes(out.data(), _blob.data(), _blob.size());
        }
        return out;
    }

    auto public_key::to_string() const noexcept -> string {
        std::string s(type_name().as_string_view());
        s += ' ';
        auto b = encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(_blob.data()), _blob.size()));
        s.append(b.as_string_view());
        if (!_comment.empty()) {
            s += ' ';
            s.append(_comment.as_string_view());
        }
        return string(s);
    }

    bool public_key::is_certificate() const noexcept {
        detail::ParsedKey pk;
        return _parse(pk) && pk.cert;
    }

    bool public_key::verify(span<const byte> data, span<const byte> signature) const noexcept {
        detail::ParsedKey pk;
        if (!_parse(pk)) {
            return false;
        }
        detail::Reader r(reinterpret_cast<const uint8_t*>(signature.data()), signature.size());
        detail::Span alg = r.string();
        if (!r.ok()) {
            return false;
        }
        return detail::verify(pk.key, alg.view(), reinterpret_cast<const uint8_t*>(data.data()), data.size(), reinterpret_cast<const uint8_t*>(signature.data()),
                              signature.size());
    }

    expected<private_key, io::error> private_key::parse(span<const byte> text, string_view passphrase) noexcept {
        return _parse(text, passphrase, string_view());
    }

    // read_secret's exception (its page) answered as this noexcept load's
    // error (DESIGN 1151; it ended the program): std::system_error, a path
    // whose reads wait (a device; a FIFO but on macOS) where the reactor's
    // thread cannot be made, its code kept
    expected<private_key, io::error> private_key::load(string_view path, string_view passphrase) noexcept {
        try {
            auto text = crypto::read_secret(path);
            if (!text) {
                return unexpected(text.error());
            }
            return _parse(span<const byte>(*text), passphrase, path);
        } catch (const std::system_error& e) {
            return unexpected(io::error(e.code(), "read", string(path)));
        }
    }
}

namespace sgcl::inline v1::net::ssh {
    string public_key::fingerprint() const noexcept {
        return string(detail::fingerprint_of(_data(), _blob.size()));
    }

    bool public_key::_parse(detail::ParsedKey& pk) const noexcept {
        return !_blob.empty() && detail::parse_key(_data(), _blob.size(), pk);
    }
}
