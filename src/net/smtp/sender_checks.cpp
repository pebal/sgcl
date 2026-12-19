//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/smtp/sender_checks.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/arc.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dmarc.h>
#include <sgcl/net/smtp/authentication_results.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/spf.h>

#include <sgcl/net/smtp/sender_checks.h>
#include <sgcl/encoding/email.h>
#include <src/net/smtp/sender_checks_state.h>
#include <src/net/dkim_state.h>
#include <src/net/detail/mail_auth.h>
#include <string>
#include <string_view>
#include <vector>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::smtp {
    auto sender_verdict::results(const string& authserv_id) const -> authentication_results {
        authentication_results out;
        out.authserv_id = authserv_id;
        using method_result = authentication_results::method_result;
        if (spf) {
            method_result m{string("spf"), spf::to_string(spf->status), string(), {}};
            if (spf->status != spf::status::pass && spf->status != spf::status::none) {
                m.reason = spf->reason.empty() ? spf->mechanism : spf->reason;
            }
            if (!spf->domain.empty()) {
                m.properties.push_back({string("smtp.mailfrom"), spf->domain});
            }
            out.results.push_back(std::move(m));
        }
        if (dkim) {
            if (dkim->empty()) {
                out.results.push_back(method_result{string("dkim"), string("none"), string(), {}});
            }
            for (auto& d : *dkim) {
                method_result m{string("dkim"), dkim::to_string(d.status), d.reason, {}};
                if (!d.domain.empty()) {
                    m.properties.push_back({string("header.d"), d.domain});
                }
                if (!d.identity.empty()) {
                    m.properties.push_back({string("header.i"), d.identity});
                }
                if (!d.selector.empty()) {
                    m.properties.push_back({string("header.s"), d.selector});
                }
                if (!d.algorithm.empty()) {
                    m.properties.push_back({string("header.a"), d.algorithm});
                }
                if (!d.signature.empty()) {
                    m.properties.push_back({string("header.b"), string(d.signature.as_string_view().substr(0, 8))});
                }
                out.results.push_back(std::move(m));
            }
        }
        if (dmarc) {
            method_result m{string("dmarc"), dmarc::to_string(dmarc->status), string(), {}};
            if (dmarc->status != dmarc::status::pass && dmarc->status != dmarc::status::none) {
                m.reason = dmarc->reason;
            }
            if (dmarc->record) {
                m.properties.push_back({string("policy.dmarc"), dmarc::to_string(dmarc->disposition)});
            }
            if (!dmarc->domain.empty()) {
                m.properties.push_back({string("header.from"), dmarc->domain});
            }
            out.results.push_back(std::move(m));
        }
        if (arc && arc->status != arc::status::none) {
            method_result m{string("arc"), arc::to_string(arc->status), string(), {}};
            if (arc->status == arc::status::fail) {
                m.reason = arc->reason;
            }
            if (arc->status == arc::status::pass && arc->oldest_pass > 0) {
                m.properties.push_back({string("header.oldest-pass"), string(std::string_view(std::to_string(arc->oldest_pass)))});
            }
            out.results.push_back(std::move(m));
        }
        return out;
    }

    namespace detail {
        std::string from_domain(const vector<net::detail::MailHeaderField>& fields) {
            const net::detail::MailHeaderField* from = nullptr;
            for (auto& f : fields) {
                if (net::detail::mail_iequal(f.name, "from")) {
                    if (from) {
                        return std::string();
                    }
                    from = &f;
                }
            }
            if (!from) {
                return std::string();
            }
            std::string value;
            for (char c : from->raw.substr(from->raw.find(':') + 1)) {
                if (c != '\r' && c != '\n') {
                    value += c;
                }
            }
            auto list = encoding::email::address::parse_list(string(net::detail::mail_trim(value)));
            if (!list || list->empty()) {
                return std::string();
            }
            std::string domain;
            for (auto& a : *list) {
                std::string d = net::detail::mail_domain(a.domain().as_string_view());
                if (d.empty() || (!domain.empty() && d != domain)) {
                    return std::string();
                }
                domain = d;
            }
            return domain;
        }

        async::task<smtp::sender_verdict> check_sender(string message, smtp::envelope e, smtp::sender_checks o) {
            smtp::sender_verdict a;
            if (o.spf) {
                spf::options so;
                so.dns = o.dns;
                so.receiver = o.authserv_id;
                a.spf = co_await spf::async_check(e.client.address(), e.from, e.helo, so);
            }
            if (o.dkim || o.dmarc) {
                dkim::verify_options vo;
                vo.dns = o.dns;
                a.dkim = co_await dkim::async_verify(message, vo);
            }
            if (o.dmarc) {
                // rules-lint: ok the program's message, copied at the call, held for the call it awaits
                net::dkim::detail::DkimText text(message.as_string_view());
                auto split = net::detail::mail_split(text.view);
                dmarc::options mo;
                mo.dns = o.dns;
                // rules-lint: ok a domain of the program's message, held for the call it awaits
                std::string domain = from_domain(split.fields);
                spf::result none;
                a.dmarc = co_await dmarc::async_check(string(domain), a.spf ? *a.spf : none, *a.dkim, mo);
            }
            if (!o.dkim) {
                a.dkim = nullopt;
            }
            if (o.arc) {
                arc::verify_options vo;
                vo.dns = o.dns;
                a.arc = co_await arc::async_verify(message, vo);
            }
            co_return a;
        }

        std::string claimed_authserv_id(std::string_view s, std::string_view specials) {
            size_t i = 0;
            for (;;) {
                while (i < s.size() && (net::detail::mail_wsp(s[i]) || s[i] == '\r' || s[i] == '\n')) {
                    ++i;
                }
                if (i >= s.size() || s[i] != '(') {
                    break;
                }
                int depth = 0;
                while (i < s.size()) {
                    char c = s[i++];
                    if (c == '\\') {
                        ++i;
                    } else if (c == '(') {
                        ++depth;
                    } else if (c == ')' && --depth == 0) {
                        break;
                    }
                }
            }
            std::string out;
            if (i < s.size() && s[i] == '"') {
                for (++i; i < s.size() && s[i] != '"'; ++i) {
                    if (s[i] == '\\' && i + 1 < s.size()) {
                        ++i;
                    } else if (s[i] == '\r' || s[i] == '\n') {
                        continue;   // folding
                    }
                    out += s[i];
                }
                return out;
            }
            while (i < s.size() && uint8_t(s[i]) > 0x20 && uint8_t(s[i]) != 0x7F && specials.find(s[i]) == std::string_view::npos) {
                out += s[i++];
            }
            return out;
        }

        // The field (folded, with its CRLF) in `out`, and the parts of the
        // message (views of `text`) that follow it, in order: the message
        // less the fields that claim the same authserv-id
        static void results_parts(const net::dkim::detail::DkimText& text, const authentication_results& r, std::string& out, std::vector<std::string_view>& parts) {
            out = "Authentication-Results: ";
            std::string value(r.to_string().as_string_view());
            // folded at a space outside quotes where a line would pass 78 columns
            size_t col = out.size();
            size_t at = 0;
            while (at < value.size()) {
                size_t end = at;
                bool quoted = false;
                while (end < value.size() && (quoted || value[end] != ' ')) {
                    if (value[end] == '\\' && quoted) {
                        ++end;
                    } else if (value[end] == '"') {
                        quoted = !quoted;
                    }
                    ++end;
                }
                std::string_view word = std::string_view(value).substr(at, std::min(end, value.size()) - at);
                if (at > 0) {
                    if (col + 1 + word.size() > 78) {
                        out += "\r\n\t";
                        col = 8;
                    } else {
                        out += ' ';
                        ++col;
                    }
                }
                out += word;
                col += word.size();
                at = end + 1;
            }
            out += "\r\n";
            auto split = net::detail::mail_split(text.view);
            size_t kept = 0;
            for (auto& f : split.fields) {
                if (net::detail::mail_iequal(f.name, "Authentication-Results")) {
                    // the id read leniently up to RFC 2045's specials, then
                    // up to parse's (a token may hold a special of RFC
                    // 2045's, "mx.example:25"); the rest of the field is
                    // not read either time. A field of an id that only
                    // starts with ours and a special ("mx.example:25" when
                    // ours is "mx.example") goes too, on purpose: a lenient
                    // reader downstream would take it for ours
                    std::string_view value = f.raw.substr(f.raw.find(':') + 1);
                    bool ours = false;
                    for (std::string_view stops : {Rfc2045Specials, ParseSpecials}) {
                        std::string claimed = claimed_authserv_id(value, stops);
                        if (!claimed.empty() && net::detail::mail_iequal(claimed, r.authserv_id.as_string_view())) {
                            ours = true;
                            break;
                        }
                    }
                    if (ours) {
                        // a forged field of this receiver's: out
                        parts.push_back(text.view.substr(kept, size_t(f.raw.data() - text.view.data()) - kept));
                        kept = size_t(f.raw.data() - text.view.data()) + f.raw.size();
                    }
                }
            }
            parts.push_back(text.view.substr(kept));
        }

        std::string with_results(std::string_view message, const authentication_results& r) {
            net::dkim::detail::DkimText text(message);
            std::string out;
            std::vector<std::string_view> parts;
            results_parts(text, r, out, parts);
            size_t n = out.size();
            for (auto p : parts) {
                n += p.size();
            }
            out.reserve(n);
            for (auto p : parts) {
                out.append(p.data(), p.size());
            }
            return out;
        }

        string with_results_string(std::string_view message, const authentication_results& r) {
            net::dkim::detail::DkimText text(message);
            std::string field;
            std::vector<std::string_view> parts;
            results_parts(text, r, field, parts);
            size_t n = field.size();
            for (auto p : parts) {
                n += p.size();
            }
            // one string of the field and the message, written once
            return sgcl::detail::StringAccess::filled<string>(n, [&](char* at) {
                sgcl::detail::copy_bytes(at, field.data(), field.size());
                at += field.size();
                for (auto p : parts) {
                    sgcl::detail::copy_bytes(at, p.data(), p.size());
                    at += p.size();
                }
            });
        }
    }
}

namespace sgcl::inline v1::net::smtp {
    async::task<sender_verdict> async_check_sender(string message, envelope e, sender_checks o) noexcept {
        return detail::check_sender(std::move(message), std::move(e), std::move(o));
    }
}
