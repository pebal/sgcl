//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/known_hosts.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ssh/keys.h>

#include <sgcl/net/ssh/known_hosts.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha1.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>
#include <src/net/ssh/keys_state.h>
#include <sgcl/io/os.h>
#include <sgcl/time/datetime.h>
#include <src/net/ssh/known_hosts_state.h>
#include <mutex>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        std::string known_name(std::string_view host, uint16_t port) {
            if (port == 22) {
                return std::string(host);
            }
            return "[" + std::string(host) + "]:" + std::to_string(port);
        }

        bool hashed_matches(std::string_view field, std::string_view name) {
            if (field.substr(0, 3) != "|1|") {
                return false;
            }
            std::string_view rest = field.substr(3);
            size_t bar = rest.find('|');
            if (bar == std::string_view::npos) {
                return false;
            }
            auto salt = encoding::base64::standard.decode(string(rest.substr(0, bar)));
            auto hash = encoding::base64::standard.decode(string(rest.substr(bar + 1)));
            if (!salt || !hash || hash->size() != 20) {
                return false;
            }
            auto mac = crypto::hmac<crypto::sha1>::of(span<const byte>(reinterpret_cast<const byte*>(name.data()), name.size()), salt->as_slice());
            return std::memcmp(mac.data(), hash->data(), 20) == 0;
        }

        bool patterns_match(std::string_view patterns, std::string_view name) {
            if (patterns.substr(0, 3) == "|1|") {
                return hashed_matches(patterns, name);
            }
            bool matched = false;
            size_t from = 0;
            while (from <= patterns.size()) {
                size_t comma = patterns.find(',', from);
                std::string_view p = patterns.substr(from, comma == std::string_view::npos ? std::string_view::npos : comma - from);
                if (!p.empty()) {
                    bool negated = p[0] == '!';
                    if (negated) {
                        p.remove_prefix(1);
                    }
                    if (glob(p, name)) {
                        if (negated) {
                            return false;
                        }
                        matched = true;
                    }
                }
                if (comma == std::string_view::npos) {
                    break;
                }
                from = comma + 1;
            }
            return matched;
        }

        namespace {
            // What a line of the file is (DESIGN 1485): an entry kept, a line
            // passed over (a comment, an empty line, an unmarked line that does
            // not read, a marked one of a well-formed key of a kind not read
            // here), or one that refuses the file
            enum class KnownRead : uint8_t {
                kept,
                passed,
                refused,
            };

            // A hashed name as ssh-keygen -H writes it: "|1|", the salt in
            // base64, '|', the HMAC-SHA1 in base64 (20 bytes); hashed_matches
            // reads nothing else
            bool hashed_readable(std::string_view field) {
                if (field.substr(0, 3) != "|1|") {
                    return false;
                }
                std::string_view rest = field.substr(3);
                const size_t bar = rest.find('|');
                if (bar == std::string_view::npos) {
                    return false;
                }
                auto salt = encoding::base64::standard.decode(string(rest.substr(0, bar)));
                auto hash = encoding::base64::standard.decode(string(rest.substr(bar + 1)));
                return salt && hash && hash->size() == 20;
            }

            // "type base64 ..." whose type the library does not read, the base64
            // decoding and the blob's own type name the word: a well-formed key
            // of another kind (ssh-dss, a security key's), which check() could
            // never accept. Anything else that does not read is damaged
            bool other_kind(std::string_view rest) {
                size_t i = 0;
                while (i < rest.size() && rest[i] != ' ' && rest[i] != '\t') {
                    ++i;
                }
                const std::string_view type = rest.substr(0, i);
                while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t')) {
                    ++i;
                }
                size_t e = i;
                while (e < rest.size() && rest[e] != ' ' && rest[e] != '\t' && rest[e] != '\r') {
                    ++e;
                }
                KeyKind kind;
                bool cert;
                if (type.empty() || e == i || kind_of_name(type, kind, cert)) {
                    return false;
                }
                auto blob = encoding::base64::standard.decode(string(rest.substr(i, e - i)));
                if (!blob) {
                    return false;
                }
                Reader r(reinterpret_cast<const uint8_t*>(blob->data()), blob->size());
                const Span name = r.string();
                return r.ok() && name.view() == type;
            }

            KnownRead read_known_line(std::string_view line, KnownEntry& out, const char*& why) {
                if (!line.empty() && line.back() == '\r') {
                    line.remove_suffix(1);
                }
                auto skip = [&](size_t i) {
                    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
                        ++i;
                    }
                    return i;
                };
                auto word = [&](size_t& i) {
                    size_t b = i;
                    while (i < line.size() && line[i] != ' ' && line[i] != '\t') {
                        ++i;
                    }
                    return line.substr(b, i - b);
                };
                size_t i = skip(0);
                if (i == line.size() || line[i] == '#') {
                    return KnownRead::passed;
                }
                std::string_view first = word(i);
                out.marker = KnownPlain;
                if (first == "@cert-authority") {
                    out.marker = KnownCertAuthority;
                } else if (first == "@revoked") {
                    out.marker = KnownRevoked;
                } else if (first[0] == '@') {
                    // sshd(8): a marker "must be one of" the two; a misspelt
                    // @revoked passed over would trust the key it names
                    why = "a marker that is neither @revoked nor @cert-authority";
                    return KnownRead::refused;
                }
                const bool marked = out.marker != KnownPlain;
                const bool revoked = out.marker == KnownRevoked;
                std::string_view patterns = first;
                if (marked) {
                    i = skip(i);
                    patterns = word(i);
                    if (patterns.empty()) {
                        why = revoked ? "a @revoked line without its host patterns" : "a @cert-authority line without its host patterns";
                        return KnownRead::refused;
                    }
                    if (patterns[0] == '|' && !hashed_readable(patterns)) {
                        why = revoked ? "a @revoked line whose hashed name does not read" : "a @cert-authority line whose hashed name does not read";
                        return KnownRead::refused;
                    }
                }
                i = skip(i);
                const std::string_view rest = line.substr(i);
                auto key = ssh::public_key::parse(rest);
                if (!key) {
                    if (!marked || other_kind(rest)) {
                        return KnownRead::passed;
                    }
                    why = revoked ? "a @revoked line whose key does not read" : "a @cert-authority line whose key does not read";
                    return KnownRead::refused;
                }
                if (patterns.empty()) {
                    return KnownRead::passed;
                }
                out.patterns = string(patterns);
                out.key = *key;
                return KnownRead::kept;
            }

            // Built on the failure path alone: the name, the line's number,
            // what it is; no byte of the line
            SGCL_NOINLINE io::error known_line_error(std::string_view name, size_t line, const char* why) {
                return io::error(net::make_error_code(net::errc::invalid_known_hosts), "ssh known_hosts",
                                 string::concat(name, ":", std::to_string(line), ": ", std::string_view(why)));
            }

            // The lines of a text read into entries; the error of the first
            // line that refuses it
            optional<io::error> read_known(std::string_view text, std::string_view name, vector<KnownEntry>& out) {
                size_t from = 0;
                size_t number = 1;
                while (from < text.size()) {
                    size_t nl = text.find('\n', from);
                    std::string_view line = text.substr(from, nl == std::string_view::npos ? std::string_view::npos : nl - from);
                    KnownEntry e;
                    const char* why = nullptr;
                    switch (read_known_line(line, e, why)) {
                        case KnownRead::kept:
                            out.push_back(std::move(e));
                            break;
                        case KnownRead::passed:
                            break;
                        case KnownRead::refused:
                            return known_line_error(name, number, why);
                    }
                    if (nl == std::string_view::npos) {
                        break;
                    }
                    from = nl + 1;
                    ++number;
                }
                return nullopt;
            }
        }

        bool host_and_port(std::string_view address, std::string& host, uint16_t& port) {
            std::string_view v = address;
            if (auto hp = split_host_port(v)) {
                auto p = parse_port(hp->port);
                if (!p || hp->host.empty()) {
                    return false;
                }
                host.assign(hp->host);
                port = *p;
            } else {
                if (v.empty() || v.find(':') != std::string_view::npos) {
                    return false;
                }
                host.assign(v);
                port = 22;
            }
            for (auto& c : host) {
                c = lower(c);
            }
            return true;
        }

        bool host_certificate_holds(const certificate& c, std::string_view host, uint64_t now) noexcept {
            if (c.type != certificate_type::host || now < c.valid_after || now >= c.valid_before || !critical_options_known(c)) {
                return false;
            }
            if (c.principals.empty()) {
                return true;
            }
            for (const auto& p : c.principals) {
                if (glob(p.as_string_view(), host)) {
                    return true;
                }
            }
            return false;
        }
    }

    known_hosts::known_hosts() noexcept
    : _s(make_tracked<detail::KnownHostsState>()) {
    }

    // read_text's exceptions (its page) answered as this noexcept load's
    // error (DESIGN 1151; they ended the program): std::system_error, a path
    // whose reads wait (a device; a FIFO but on macOS) where the reactor's
    // thread cannot be made, its code kept; length_error, a file longer
    // than a string holds (4 GiB), file_too_large
    expected<known_hosts, io::error> known_hosts::load(const string& path) noexcept {
        known_hosts k;
        k._s->path = path;
        expected<string, io::error> text;
        try {
            text = io::read_text(path);
        } catch (const std::system_error& e) {
            return unexpected(io::error(e.code(), "read", path));
        } catch (const std::length_error&) {
            return unexpected(io::error(std::make_error_code(std::errc::file_too_large), "read", path));
        }
        if (!text) {
            if (text.error().is_not_found()) {
                return k;
            }
            return unexpected(text.error());
        }
        if (auto e = detail::read_known(text->as_string_view(), path.as_string_view(), k._s->entries)) {
            return unexpected(std::move(*e));
        }
        return k;
    }

    auto known_hosts::parse(string_view text, string_view name) noexcept -> expected<known_hosts, io::error> {
        known_hosts k;
        if (auto e = detail::read_known(text, name, k._s->entries)) {
            return unexpected(std::move(*e));
        }
        return k;
    }

    auto known_hosts::check(string_view address, const ssh::public_key& key) const noexcept -> expected<void, io::error> {
        std::string host;
        uint16_t port;
        if (!detail::host_and_port(address, host, port)) {
            return unexpected(io::error(net::make_error_code(net::errc::invalid_address), "ssh known_hosts", string(address)));   // the address copied on the failure path
        }
        const std::string name = detail::known_name(host, port);
        optional<ssh::certificate> cert = key.is_certificate() ? key.certificate() : nullopt;
        bool known_other = false;
        bool ok = false;
        std::lock_guard<std::mutex> g(_s->m);
        for (const auto& e : _s->entries) {
            if (!detail::patterns_match(e.patterns.as_string_view(), name)) {
                continue;
            }
            if (e.marker == detail::KnownRevoked) {
                if (e.key == key || (cert && (e.key == cert->signature_key || e.key == cert->key))) {
                    return unexpected(detail::known_error(net::errc::ssh_host_key_revoked, address, "the key is revoked"));
                }
                continue;
            }
            if (e.marker == detail::KnownCertAuthority) {
                if (cert && e.key == cert->signature_key && detail::host_certificate_holds(*cert, host, uint64_t(time::now().unix_seconds()))) {
                    ok = true;
                }
                continue;
            }
            if (e.key == key || (cert && e.key == cert->key)) {   // a certificate of a key known plainly: that key (ssh's "retry with plain key")
                ok = true;
            } else if (detail::same_kind(e.key, key)) {
                known_other = true;
            }
        }
        if (ok) {
            return {};
        }
        if (known_other) {
            return unexpected(detail::known_error(net::errc::ssh_host_key_mismatch, address, "the host is known with another key"));
        }
        return unexpected(detail::known_error(net::errc::ssh_host_key_unknown, address, "the host is not known"));
    }

    auto known_hosts::add(string_view address, const ssh::public_key& key, bool hashed) const noexcept -> expected<void, io::error> {
        std::string host;
        uint16_t port;
        if (!detail::host_and_port(address, host, port)) {
            return unexpected(io::error(net::make_error_code(net::errc::invalid_address), "ssh known_hosts", string(address)));   // the address copied on the failure path
        }
        std::string name = detail::known_name(host, port);
        if (hashed) {
            vector<byte> salt = crypto::random::bytes(20);
            auto mac = crypto::hmac<crypto::sha1>::of(span<const byte>(reinterpret_cast<const byte*>(name.data()), name.size()), salt.as_slice());
            // rules-lint: ok K6: a hashed host's salt and HMAC, public in the file
            name = "|1|" + std::string(encoding::base64::standard.encode(salt.as_slice()).as_string_view()) + "|" +
                   // rules-lint: ok K6: a hashed host's salt and HMAC, public in the file
                   std::string(encoding::base64::standard.encode(span<const byte>(mac.data(), mac.size())).as_string_view());
        }
        detail::KnownEntry e;
        e.patterns = string(name);
        e.key = key.with_comment(string());
        std::string line = name + " " + std::string(e.key.to_string().as_string_view()) + "\n";
        std::lock_guard<std::mutex> g(_s->m);
        if (!_s->path.empty()) {
            auto f = io::open(_s->path, io::open_flags::write | io::open_flags::create | io::open_flags::append, io::permissions(0600));
            if (!f) {
                return unexpected(f.error());
            }
            // write's std::system_error (its page: a file the reactor serves,
            // a device, whose write waits where the reactor's thread cannot
            // be made) answered as this noexcept add's error, the file closed
            // (DESIGN 1151; it ended the program)
            expected<size_t, io::error> w;
            try {
                w = f->write(string(line));
            } catch (const std::system_error& e) {
                (void)f->close();
                return unexpected(io::error(e.code(), "write", _s->path));
            }
            if (!w) {
                (void)f->close();
                return unexpected(w.error());
            }
            if (auto c = f->close(); !c) {
                return c;
            }
        }
        _s->entries.push_back(std::move(e));
        return {};
    }

    auto known_hosts::to_string() const noexcept -> string {
        std::string out;
        std::lock_guard<std::mutex> g(_s->m);
        for (const auto& e : _s->entries) {
            if (e.marker == detail::KnownCertAuthority) {
                out += "@cert-authority ";
            } else if (e.marker == detail::KnownRevoked) {
                out += "@revoked ";
            }
            out.append(e.patterns.as_string_view());
            out += ' ';
            out.append(e.key.to_string().as_string_view());
            out += '\n';
        }
        return string(out);
    }

    size_t known_hosts::size() const noexcept {
        std::lock_guard<std::mutex> g(_s->m);
        return _s->entries.size();
    }

    auto known_hosts::path() const noexcept -> string {
        std::lock_guard<std::mutex> g(_s->m);
        return _s->path;
    }
}

namespace sgcl::inline v1::net::ssh {
    auto known_hosts::default_path() noexcept -> string {
        auto home = io::getenv(string("HOME"));
        return string(std::string(home ? home->as_string_view() : std::string_view()) + "/.ssh/known_hosts");
    }
}
