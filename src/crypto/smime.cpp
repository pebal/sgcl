//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/smime.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/base64.h>
#include <src/crypto/detail/smime.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::crypto::detail::smime {
    std::string_view canonical(std::string_view in, std::string& storage) {
        // the first bare LF: none (an entity written with CRLF, as S/MIME
        // sends it) and the input is the canonical form
        size_t at = 0;
        for (;; ++at) {
            const void* nl = at < in.size() ? std::memchr(in.data() + at, '\n', in.size() - at) : nullptr;
            if (!nl) {
                return in;
            }
            at = size_t(static_cast<const char*>(nl) - in.data());
            if (at == 0 || in[at - 1] != '\r') {
                break;
            }
        }
        storage.clear();
        storage.reserve(in.size() + in.size() / 32);
        storage.append(in.data(), at);
        for (size_t i = at; i < in.size(); ++i) {
            if (in[i] == '\n' && (i == 0 || in[i - 1] != '\r')) {
                storage += '\r';
            }
            storage += in[i];
        }
        return storage;
    }

    Entity read_entity(std::string_view m) {
        Entity e;
        size_t at = 0;
        std::string name, value;
        bool type_seen = false, encoding_seen = false;
        auto flush = [&] {
            // the name without the white space before its colon (RFC 5322
            // §4.5.8, obs-optional, has "Content-Type :" read as
            // Content-Type: so it is counted here, or a second one would
            // pass unseen)
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
                name.pop_back();
            }
            if (name.empty()) {
                return;
            }
            const std::string n = lower(name);
            size_t a = value.find_first_not_of(" \t");
            size_t b = value.find_last_not_of(" \t\r\n");
            const std::string v = a == std::string::npos ? std::string() : value.substr(a, b - a + 1);
            if (n == "content-type") {
                e.twice |= type_seen;
                type_seen = true;
                e.content_type_field = v;
                e.content_type = lower(v.substr(0, v.find(';')));
                size_t ta = e.content_type.find_first_not_of(" \t"), tb = e.content_type.find_last_not_of(" \t");
                e.content_type = ta == std::string::npos ? std::string() : e.content_type.substr(ta, tb - ta + 1);
            } else if (n == "content-transfer-encoding") {
                e.twice |= encoding_seen;
                encoding_seen = true;
                e.transfer_encoding = lower(v);
            }
            name.clear();
            value.clear();
        };
        while (at < m.size()) {
            size_t end = m.find('\n', at);
            if (end == std::string_view::npos) {
                return e;   // no empty line: no body
            }
            std::string_view line = m.substr(at, end - at);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            at = end + 1;
            if (line.empty()) {
                flush();
                e.body = at;
                e.ok = true;
                return e;
            }
            if (line[0] == ' ' || line[0] == '\t') {
                value += std::string(line);   // folded
                continue;
            }
            flush();
            size_t colon = line.find(':');
            if (colon == std::string_view::npos) {
                return e;
            }
            name = std::string(line.substr(0, colon));
            value = std::string(line.substr(colon + 1));
        }
        return e;
    }

    std::string param(std::string_view field, std::string_view key) {
        const size_t n = field.size();
        size_t at = field.find(';');
        // white space and comments (nested, with their quoted pairs);
        // false for a comment without its end
        auto skip_cfws = [&]() -> bool {
            for (;;) {
                while (at < n && (field[at] == ' ' || field[at] == '\t')) {
                    ++at;
                }
                if (at == n || field[at] != '(') {
                    return true;
                }
                size_t depth = 0;
                while (at < n) {
                    const char c = field[at++];
                    if (c == '\\') {
                        if (at == n) {
                            return false;
                        }
                        ++at;
                    } else if (c == '(') {
                        ++depth;
                    } else if (c == ')' && --depth == 0) {
                        break;
                    }
                }
                if (depth != 0) {
                    return false;
                }
            }
        };
        std::string found;
        bool seen = false;
        while (at < n) {
            if (field[at] != ';') {
                return std::string();   // a parameter not followed by ';' or the end
            }
            ++at;
            if (!skip_cfws()) {
                return std::string();
            }
            if (at == n) {
                break;                  // a ';' at the end
            }
            const size_t name_at = at;
            while (at < n && sgcl::detail::token_byte(static_cast<unsigned char>(field[at]))) {
                ++at;
            }
            if (at == name_at) {
                return std::string();
            }
            const std::string name = lower(field.substr(name_at, at - name_at));
            if (!skip_cfws() || at == n || field[at] != '=') {
                return std::string();
            }
            ++at;
            if (!skip_cfws() || at == n) {
                return std::string();
            }
            std::string value;
            if (field[at] == '"') {
                for (++at;;) {
                    if (at == n) {
                        return std::string();   // a quoted string without its end
                    }
                    char c = field[at++];
                    if (c == '"') {
                        break;
                    }
                    if (c == '\\') {
                        if (at == n) {
                            return std::string();
                        }
                        c = field[at++];
                    }
                    value += c;
                }
            } else {
                const size_t value_at = at;
                while (at < n && value_byte(static_cast<unsigned char>(field[at]))) {
                    ++at;
                }
                if (at == value_at) {
                    return std::string();
                }
                value.assign(field.substr(value_at, at - value_at));
            }
            if (!skip_cfws()) {
                return std::string();
            }
            if (name == key) {
                if (seen) {
                    return std::string();   // given twice: which one a reader takes differs
                }
                seen = true;
                found = std::move(value);
            } else if (name.size() > key.size() && name.compare(0, key.size(), key) == 0 && name[key.size()] == '*') {
                return std::string();       // key* or key*0 (RFC 2231): a reader of RFC 2231 takes that one
            }
        }
        return found;
    }

    expected<vector<byte>, error> base64_body(std::string_view body) {
        auto space = [](char c) {
            return c == '\r' || c == '\n' || c == ' ' || c == '\t';
        };
        size_t chars = 0;
        for (char c : body) {
            chars += space(c) ? 0 : 1;
        }
        const auto& b64 = encoding::base64::standard;
        auto fail = [] {
            return unexpected(error(errc::malformed, string("sgcl::crypto::smime: a body that is not base64")));
        };
        if (chars % 4 != 0) {
            return fail();
        }
        // decoded a piece at a time from a buffer of the characters without
        // the white space, straight into the result: whole groups of four
        // in every piece, the padding only in the last
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, b64.max_decoded_size(chars));
        char piece[4096];
        size_t k = 0, written = 0, seen = 0;
        for (size_t i = 0; i <= body.size(); ++i) {
            if (i < body.size()) {
                if (space(body[i])) {
                    continue;
                }
                piece[k++] = body[i];
                ++seen;
                if (k < sizeof piece) {
                    continue;
                }
            }
            if (k == 0) {
                continue;
            }
            auto d = b64.decode_to(span<byte>(out.data() + written, out.size() - written), string_view(piece, k));
            // a piece before the last decodes whole: padding there ends the data before its end
            if (!d || (seen < chars && *d != k / 4 * 3)) {
                return fail();
            }
            written += *d;
            k = 0;
        }
        out.resize(written);
        return out;
    }

    size_t base64_lines_size(size_t n) noexcept {
        const size_t chars = encoding::base64::standard.encoded_size(n);
        return chars + (chars + 63) / 64 * 2;
    }

    char* put_base64_lines(char* o, span<const byte> der) {
        const auto& b64 = encoding::base64::standard;
        for (size_t i = 0; i < der.size(); i += 48) {
            const size_t n = der.size() - i < 48 ? der.size() - i : 48;
            o += b64.encode_to(span<char>(o, 64), der.subspan(i, n));
            *o++ = '\r';
            *o++ = '\n';
        }
        return o;
    }

    vector<byte> mime_out(std::initializer_list<std::string_view> before, span<const byte> der, std::string_view after) {
        size_t n = base64_lines_size(der.size()) + after.size();
        for (const auto& p : before) {
            n += p.size();
        }
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, n);
        char* o = reinterpret_cast<char*>(out.data());
        for (const auto& p : before) {
            sgcl::detail::copy_bytes(o, p.data(), p.size());
            o += p.size();
        }
        o = put_base64_lines(o, der);
        sgcl::detail::copy_bytes(o, after.data(), after.size());
        return out;
    }

    const char* micalg(x509::key_kind k) noexcept {
        switch (k) {
            case x509::key_kind::p384: return "sha-384";
            case x509::key_kind::p521:
            case x509::key_kind::ed25519: return "sha-512";
            default: return "sha-256";
        }
    }
}

namespace sgcl::inline v1::crypto::smime {
    expected<vector<byte>, error> sign(span<const byte> entity, const x509::certificate& signer, const x509::signing_key& key, const cms::sign_options& o) {
        using namespace crypto::detail::smime;
        std::string storage;
        const std::string_view body = canonical(std::string_view(reinterpret_cast<const char*>(entity.data()), entity.size()), storage);
        cms::sign_options so = o;
        so.detached = true;
        auto sd = cms::sign(span<const byte>(reinterpret_cast<const byte*>(body.data()), body.size()), signer, key, so);
        if (!sd) {
            return unexpected(sd.error());
        }
        auto r = random::bytes(16);
        std::string boundary = "----sgcl-";
        static constexpr char hex[] = "0123456789ABCDEF";
        for (auto b : r) {
            boundary += hex[uint8_t(b) >> 4];
            boundary += hex[uint8_t(b) & 15];
        }
        // the message written once into its vector: the entity where it
        // lies, the signature's base64 straight into its lines
        const std::string head = "MIME-Version: 1.0\r\nContent-Type: multipart/signed; protocol=\"application/pkcs7-signature\"; micalg=" +
                                 std::string(micalg(key.kind())) + "; boundary=\"" + boundary + "\"\r\n\r\nThis is an S/MIME signed message\r\n\r\n--" +
                                 boundary + "\r\n";
        const std::string middle = "\r\n--" + boundary +
                                   "\r\nContent-Type: application/pkcs7-signature; name=\"smime.p7s\"\r\nContent-Transfer-Encoding: base64\r\nContent-Disposition: "
                                   "attachment; filename=\"smime.p7s\"\r\n\r\n";
        const std::string tail = "\r\n--" + boundary + "--\r\n";
        // rules-lint: ok K6: a signed message's parts and boundary, public
        return mime_out({head, body, middle}, *sd, tail);
    }

    expected<vector<byte>, error> sign(span<const byte> entity, const x509::certificate& signer, const x509::signing_key& key) {
        return smime::sign(entity, signer, key, cms::sign_options());
    }

    expected<cms::verified, error> verify(span<const byte> message, const cms::verify_options& o) noexcept {
        using namespace crypto::detail::smime;
        try {
            std::string storage;
            const std::string_view m = canonical(std::string_view(reinterpret_cast<const char*>(message.data()), message.size()), storage);
            const Entity e = read_entity(m);
            if (!e.ok) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: no header fields and body")));
            }
            if (e.twice) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: Content-Type or Content-Transfer-Encoding given twice")));
            }
            if (e.content_type == "application/pkcs7-mime" || e.content_type == "application/x-pkcs7-mime") {
                auto der = base64_body(m.substr(e.body));
                if (!der) {
                    return unexpected(der.error());
                }
                return cms::verify(*der, o);
            }
            if (e.content_type != "multipart/signed") {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: neither multipart/signed nor application/pkcs7-mime")));
            }
            const std::string boundary = param(e.content_type_field, "boundary");
            if (boundary.empty() || boundary.size() > 70) {   // RFC 2046 §5.1.1: 1 to 70 characters
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: a multipart/signed without one boundary that reads")));
            }
            const std::string delim = "--" + boundary;
            std::string_view body = m.substr(e.body);
            // the delimiter lines (RFC 2046 §5.1.1): "--" and the boundary at
            // the start of the body or after a CRLF, then white space to the
            // line's end, or "--" for the closing one; a line that only
            // begins with it (--boundaryX) is text of a part
            bool close = false;
            auto find_delim = [&](size_t from) -> size_t {
                for (size_t at = from;;) {
                    at = body.find(delim, at);
                    if (at == std::string_view::npos) {
                        return at;
                    }
                    if (at == 0 || (at >= 2 && body[at - 2] == '\r' && body[at - 1] == '\n')) {
                        size_t end = at + delim.size();
                        close = body.substr(end, 2) == "--";
                        end += close ? 2 : 0;
                        while (end < body.size() && (body[end] == ' ' || body[end] == '\t')) {
                            ++end;
                        }
                        if (end == body.size() || body.substr(end, 2) == "\r\n") {
                            return at;
                        }
                    }
                    ++at;
                }
            };
            size_t d1 = find_delim(0);
            if (d1 == std::string_view::npos || close) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: no first part")));
            }
            size_t p1 = body.find("\r\n", d1);
            if (p1 == std::string_view::npos) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: no first part")));
            }
            p1 += 2;
            size_t d2 = find_delim(p1);
            if (d2 == std::string_view::npos || d2 < p1 + 2 || close) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: no second part")));
            }
            const std::string_view signed_part = body.substr(p1, d2 - 2 - p1);   // the CRLF before a delimiter is the delimiter's
            size_t p2 = body.find("\r\n", d2);
            size_t d3 = p2 == std::string_view::npos ? p2 : find_delim(p2 + 2);
            if (d3 == std::string_view::npos || d3 < p2 + 2) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: no signature part")));
            }
            if (!close) {   // RFC 1847 §2.1: two parts exactly, the second ended by the closing delimiter
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: a multipart/signed of more than two parts")));
            }
            const std::string_view sig_part = body.substr(p2 + 2, d3 - p2 - 2);
            const Entity se = read_entity(sig_part);
            if (se.twice) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: the signature part gives Content-Type or Content-Transfer-Encoding twice")));
            }
            if (!se.ok || (se.content_type != "application/pkcs7-signature" && se.content_type != "application/x-pkcs7-signature")) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: the second part is not application/pkcs7-signature")));
            }
            const std::string_view sig_body = sig_part.substr(se.body);
            auto der = se.transfer_encoding == "base64" ? base64_body(sig_body)
                                                        : expected<vector<byte>, error>(vector<byte>(reinterpret_cast<const byte*>(sig_body.data()),
                                                                                                     reinterpret_cast<const byte*>(sig_body.data()) + sig_body.size()));
            if (!der) {
                return unexpected(der.error());
            }
            return cms::verify_detached(*der, span<const byte>(reinterpret_cast<const byte*>(signed_part.data()), signed_part.size()), o);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(error(errc::malformed, string("sgcl::crypto::smime: bytes that do not read")));
        }
    }

    vector<byte> encrypt(span<const byte> entity, const x509::chain& recipients, const cms::encrypt_options& o) {
        using namespace crypto::detail::smime;
        std::string storage;
        const std::string_view body = canonical(std::string_view(reinterpret_cast<const char*>(entity.data()), entity.size()), storage);
        auto env = cms::encrypt(span<const byte>(reinterpret_cast<const byte*>(body.data()), body.size()), recipients, o);
        std::string().swap(storage);   // the canonical copy, when one was made, gone before the output is
        const char* type = o.cipher == cms::content_cipher::aes256_gcm ? "authEnveloped-data" : "enveloped-data";
        const std::string head = std::string("MIME-Version: 1.0\r\nContent-Type: application/pkcs7-mime; smime-type=") + type +
                                 "; name=\"smime.p7m\"\r\nContent-Transfer-Encoding: base64\r\nContent-Disposition: attachment; filename=\"smime.p7m\"\r\n\r\n";
        return mime_out({head}, env, std::string_view());
    }

    expected<vector<byte>, error> decrypt(span<const byte> message, const x509::certificate& recipient, const x509::signing_key& key) noexcept {
        using namespace crypto::detail::smime;
        try {
            const std::string_view m(reinterpret_cast<const char*>(message.data()), message.size());   // read where it lies
            const Entity e = read_entity(m);
            if (!e.ok || e.twice || (e.content_type != "application/pkcs7-mime" && e.content_type != "application/x-pkcs7-mime")) {
                return unexpected(error(errc::malformed, string("sgcl::crypto::smime: not application/pkcs7-mime")));
            }
            auto der = base64_body(m.substr(e.body));
            if (!der) {
                return unexpected(der.error());
            }
            return cms::decrypt(*der, recipient, key);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(error(errc::malformed, string("sgcl::crypto::smime: bytes that do not read")));
        }
    }
}

namespace sgcl::inline v1::crypto::smime {
    vector<byte> encrypt(span<const byte> entity, const x509::chain& recipients) {
        return smime::encrypt(entity, recipients, cms::encrypt_options());
    }
}
