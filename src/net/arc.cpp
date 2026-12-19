//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/arc.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/smtp/authentication_results.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/arc.h>
#include <sgcl/crypto/sha256.h>
#include <src/net/arc_state.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/dkim_state.h>
#include <sgcl/encoding/base64.h>
#include <algorithm>
#include <string>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::arc {
    namespace detail {
        size_t arc_instance(std::string_view value, ArcKind k) {
            std::string_view v = mail_trim(value);
            if (k == ArcKind::aar) {
                size_t semi = v.find(';');
                if (semi == std::string_view::npos) {
                    return 0;
                }
                v = mail_trim(v.substr(0, semi));
            } else {
                vector<MailTag> tags;
                if (!mail_tag_list(v, tags)) {
                    return 0;
                }
                auto i = mail_tag(tags, "i");
                if (!i) {
                    return 0;
                }
                uint64_t n = 0;
                return net::dkim::detail::dkim_number(i->value, n) && n >= 1 && n <= 1000 ? size_t(n) : 0;
            }
            size_t eq = v.find('=');
            if (eq == std::string_view::npos || mail_trim(v.substr(0, eq)) != "i") {
                return 0;
            }
            uint64_t n = 0;
            return net::dkim::detail::dkim_number(mail_trim(v.substr(eq + 1)), n) && n >= 1 && n <= 1000 ? size_t(n) : 0;
        }

        bool arc_gather(const vector<MailHeaderField>& fields, vector<ArcSet>& sets, std::string& why) {
            sets.clear();
            for (size_t f = 0; f < fields.size(); ++f) {
                std::string_view n = fields[f].name;
                ArcKind k;
                if (mail_iequal(n, "ARC-Authentication-Results")) {
                    k = ArcKind::aar;
                } else if (mail_iequal(n, "ARC-Message-Signature")) {
                    k = ArcKind::ams;
                } else if (mail_iequal(n, "ARC-Seal")) {
                    k = ArcKind::as;
                } else {
                    continue;
                }
                std::string_view raw = fields[f].raw;
                size_t i = arc_instance(raw.substr(raw.find(':') + 1), k);
                if (i == 0 || i > MaxInstances) {
                    why = i == 0 ? "an ARC field without a valid instance" : "an instance past 50";
                    return false;
                }
                if (sets.size() <= i) {
                    sets.resize(i + 1);
                }
                size_t& slot = k == ArcKind::aar ? sets[i].aar : k == ArcKind::ams ? sets[i].ams : sets[i].as;
                if (slot != SIZE_MAX) {
                    why = "an ARC field given twice in one instance";
                    return false;
                }
                slot = f;
            }
            return true;
        }

        bool arc_algorithm(std::string_view a, dkim::algorithm& out) {
            std::string v = mail_lowered(mail_trim(a));
            if (v == "rsa-sha256") {
                out = dkim::algorithm::rsa_sha256;
            } else if (v == "ed25519-sha256") {
                out = dkim::algorithm::ed25519_sha256;
            } else {
                return false;
            }
            return true;
        }

        bool arc_canonicalization(std::string_view value, dkim::canonicalization& head, dkim::canonicalization& body) {
            std::string cv = mail_lowered(value);
            size_t slash = cv.find('/');
            std::string h = cv.substr(0, slash);
            std::string bd = slash == std::string::npos ? std::string("simple") : cv.substr(slash + 1);
            auto canon = [](const std::string& s, dkim::canonicalization& out) {
                if (s == "simple") {
                    out = dkim::canonicalization::simple;
                } else if (s == "relaxed") {
                    out = dkim::canonicalization::relaxed;
                } else {
                    return false;
                }
                return true;
            };
            return canon(h, head) && canon(bd, body);
        }

        bool arc_ams_body(const MailHeaderField& f, dkim::canonicalization& body, uint64_t& length) {
            vector<MailTag> tags;
            if (!mail_tag_list(arc_value(f), tags)) {
                return false;
            }
            dkim::canonicalization head = dkim::canonicalization::simple;
            body = dkim::canonicalization::simple;
            length = UINT64_MAX;
            if (auto c = mail_tag(tags, "c"); c && !arc_canonicalization(c->value, head, body)) {
                return false;
            }
            if (auto l = mail_tag(tags, "l"); l && !net::dkim::detail::dkim_number(l->value, length)) {
                return false;
            }
            return true;
        }

        const ArcBodyHash& arc_body_hash(ArcWork& w, std::string_view body, dkim::canonicalization c, uint64_t length) {
            for (auto& b : w.bodies) {
                if (b.c == c && b.length == length) {
                    return b;
                }
            }
            const size_t k = c == dkim::canonicalization::relaxed ? 1 : 0;
            if (!w.passed[k]) {
                w.passed[k] = true;
                net::dkim::detail::DkimBody d;
                d.relaxed = k == 1;
                d.stops = w.lengths[k];
                if (length != UINT64_MAX) {
                    d.stops.push_back(length);
                }
                std::sort(d.stops.begin(), d.stops.end());
                d.stops.erase(std::unique(d.stops.begin(), d.stops.end()), d.stops.end());
                d.body(body);
                for (size_t i = 0; i < d.stops.size(); ++i) {
                    ArcBodyHash b;
                    b.c = c;
                    b.length = d.stops[i];
                    b.total = d.total;
                    if (i < d.at_stops.size()) {
                        b.hash = d.at_stops[i];   // past the body's end none: that l= exceeds it, never compared
                    }
                    w.bodies.push_back(std::move(b));
                }
                ArcBodyHash whole;
                whole.c = c;
                whole.total = d.total;
                whole.hash = d.h.value();
                w.bodies.push_back(std::move(whole));
                for (auto& b : w.bodies) {
                    if (b.c == c && b.length == length) {
                        return b;
                    }
                }
            }
            ArcBodyHash b;
            b.c = c;
            b.length = length;
            b.hash = net::dkim::detail::dkim_body_hash(body, c, length, b.total);
            w.bodies.push_back(std::move(b));
            return w.bodies.back();
        }

        // rules-lint: ok short: a signature's domain
        async::task<net::dkim::detail::DkimKeyLookup> arc_key(ArcWork& w, std::string selector, std::string domain, dkim::algorithm alg, net::dns::options o) {
            for (auto& k : w.keys) {
                if (k.alg == alg && k.selector == selector && k.domain == domain) {
                    co_return k.found;
                }
            }
            // rules-lint: ok a key from DNS, at most one TXT answer; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5
            // s, attempts rounds; sgcl/net/dns.h)
            net::dkim::detail::DkimKeyLookup found;
            if (w.deadline != time_point() && sgcl::clock::now() >= w.deadline) {
                found.status = dkim::status::temperror;
                found.why = "the verification took longer than its timeout";
                co_return found;   // not kept: the deadline, not the key
            }
            found = co_await net::dkim::detail::dkim_fetch_key(selector, domain, alg, o, w.deadline);
            if (found.status == dkim::status::temperror && w.deadline != time_point() && sgcl::clock::now() >= w.deadline) {
                found.why = "the verification took longer than its timeout";
                co_return found;   // cut by the deadline: not kept either
            }
            ArcKeyFetched k;
            k.selector = std::move(selector);
            k.domain = std::move(domain);
            k.alg = alg;
            k.found = found;
            w.keys.push_back(std::move(k));
            co_return found;
        }

        async::task<std::string> arc_verify_ams(const MailSplit& split, size_t index, int64_t now, net::dns::options o, ArcWork& w) {
            vector<MailTag> tags;
            // rules-lint: ok V3: own is an element of split.fields; split is arc_verify's local, which awaits this task to its end and does not change its fields
            const MailHeaderField& own = split.fields[index];
            if (!mail_tag_list(arc_value(own), tags)) {
                co_return std::string("message signature syntax error");
            }
            for (auto n : {"a", "b", "bh", "d", "h", "s"}) {
                if (!mail_tag(tags, n)) {
                    co_return std::string("message signature missing required tag");
                }
            }
            // rules-lint: ok the program's message's signature header; lookups bounded by their deadline, held for the call it awaits
            DkimSignature sig;
            if (!arc_algorithm(mail_tag(tags, "a")->value, sig.alg)) {
                co_return std::string("unsupported algorithm");
            }
            auto b = net::dkim::detail::dkim_base64(mail_tag(tags, "b")->value);
            auto bh = net::dkim::detail::dkim_base64(mail_tag(tags, "bh")->value);
            if (!b || !bh || b->empty()) {
                co_return std::string("message signature syntax error");
            }
            sig.b = std::move(*b);
            sig.bh = std::move(*bh);
            sig.domain = mail_domain(mail_tag(tags, "d")->value);
            sig.selector = mail_lowered(mail_tag(tags, "s")->value);
            if (!mail_valid_domain(sig.domain, false) || !mail_valid_domain(sig.selector, false)) {
                co_return std::string("message signature syntax error");
            }
            sig.names = net::dkim::detail::dkim_names(mail_tag(tags, "h")->value);
            bool from = false;
            for (auto n : sig.names) {
                if (n.empty()) {
                    co_return std::string("message signature syntax error");
                }
                if (mail_iequal(n, "arc-seal")) {
                    co_return std::string("message signature signs ARC-Seal");
                }
                from |= mail_iequal(n, "from");
            }
            if (!from) {
                co_return std::string("From field not signed");
            }
            if (auto c = mail_tag(tags, "c")) {
                if (!arc_canonicalization(c->value, sig.head, sig.body)) {
                    co_return std::string("unsupported canonicalization");
                }
            }
            if (auto l = mail_tag(tags, "l")) {
                if (!net::dkim::detail::dkim_number(l->value, sig.length)) {
                    co_return std::string("message signature syntax error");
                }
            }
            if (auto x = mail_tag(tags, "x")) {
                uint64_t xv = 0;
                if (!net::dkim::detail::dkim_number(x->value, xv)) {
                    co_return std::string("message signature syntax error");
                }
                if (now > 0 && uint64_t(now) > xv) {
                    co_return std::string("message signature expired");
                }
            }
            auto key = co_await arc_key(w, sig.selector, sig.domain, sig.alg, o);
            if (key.status != dkim::status::pass) {
                co_return std::string(key.why);
            }
            if (w.deadline != time_point() && sgcl::clock::now() >= w.deadline) {
                co_return std::string("the verification took longer than its timeout");   // l= of each set may differ: a hash of the body each
            }
            const ArcBodyHash& hashed = arc_body_hash(w, split.body, sig.body, sig.length);
            if (sig.length != UINT64_MAX && sig.length > hashed.total) {
                co_return std::string("body length tag exceeds the body");
            }
            const array<byte, 32>& body = hashed.hash;
            if (sig.bh.size() != body.size() || !crypto::detail::equal_bytes(reinterpret_cast<const unsigned char*>(body.data()), reinterpret_cast<const unsigned char*>(sig.bh.data()), body.size())) {
                co_return std::string("body hash did not verify");
            }
            auto hh = net::dkim::detail::dkim_head_hash(split.fields, sig.names, own.raw, sig.head);
            if (!arc_verify_digest(key.key, hh, sig.b)) {
                co_return std::string("message signature did not verify");
            }
            co_return std::string();
        }

        array<byte, 32> arc_seal_hash(const vector<MailHeaderField>& fields, const vector<ArcSet>& sets, size_t i, std::string_view own_raw) {
            std::string data;
            const auto relaxed = dkim::canonicalization::relaxed;
            for (size_t j = 1; j <= i; ++j) {
                net::dkim::detail::dkim_field(data, fields[sets[j].aar], relaxed);
                net::dkim::detail::dkim_field(data, fields[sets[j].ams], relaxed);
                if (j < i) {
                    net::dkim::detail::dkim_field(data, fields[sets[j].as], relaxed);
                }
            }
            std::string own = net::dkim::detail::dkim_without_b(own_raw);
            MailHeaderField f{std::string_view(own).substr(0, own.find(':')), own};
            while (!f.name.empty() && mail_wsp(f.name.back())) {
                f.name.remove_suffix(1);
            }
            net::dkim::detail::dkim_field(data, f, relaxed);
            data.resize(data.size() - 2);
            crypto::sha256 h;
            h.update(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
            return h.value();
        }

        std::vector<array<byte, 32>> arc_seal_hashes(const vector<MailHeaderField>& fields, const vector<ArcSet>& sets, size_t n) {
            const auto relaxed = dkim::canonicalization::relaxed;
            std::vector<array<byte, 32>> out(n + 1);
            crypto::sha256 before;   // the sets 1..i-1, each AAR, AMS, AS
            std::string data;
            auto add = [&](crypto::sha256& h) {
                h.update(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
            };
            for (size_t i = 1; i <= n; ++i) {
                data.clear();
                net::dkim::detail::dkim_field(data, fields[sets[i].aar], relaxed);
                net::dkim::detail::dkim_field(data, fields[sets[i].ams], relaxed);
                add(before);
                crypto::sha256 h = before;
                std::string own = net::dkim::detail::dkim_without_b(fields[sets[i].as].raw);
                MailHeaderField f{std::string_view(own).substr(0, own.find(':')), own};
                while (!f.name.empty() && mail_wsp(f.name.back())) {
                    f.name.remove_suffix(1);
                }
                data.clear();
                net::dkim::detail::dkim_field(data, f, relaxed);
                data.resize(data.size() - 2);
                add(h);
                out[i] = h.value();
                data.clear();
                net::dkim::detail::dkim_field(data, fields[sets[i].as], relaxed);
                add(before);
            }
            return out;
        }

        ArcSeal arc_parse_seal(std::string_view value) {
            ArcSeal s;
            vector<MailTag> tags;
            if (!mail_tag_list(value, tags)) {
                s.why = "seal syntax error";
                return s;
            }
            for (auto n : {"a", "b", "cv", "d", "s"}) {
                if (!mail_tag(tags, n)) {
                    s.why = "seal missing required tag";
                    return s;
                }
            }
            if (mail_tag(tags, "h")) {
                s.why = "seal with an h= tag";   // §4.1.3: an AS signs no fields of the message
                return s;
            }
            s.algorithm = std::string(mail_trim(mail_tag(tags, "a")->value));
            s.domain = mail_domain(mail_tag(tags, "d")->value);
            s.selector = mail_lowered(mail_tag(tags, "s")->value);
            std::string cv = mail_lowered(mail_tag(tags, "cv")->value);
            if (cv == "none") {
                s.cv = arc::status::none;
            } else if (cv == "pass") {
                s.cv = arc::status::pass;
            } else if (cv == "fail") {
                s.cv = arc::status::fail;
            } else {
                s.why = "seal of an unknown cv";
                return s;
            }
            if (!arc_algorithm(s.algorithm, s.alg)) {
                s.why = "unsupported algorithm";
                return s;
            }
            if (!mail_valid_domain(s.domain, false) || !mail_valid_domain(s.selector, false)) {
                s.why = "seal syntax error";
                return s;
            }
            auto b = net::dkim::detail::dkim_base64(mail_tag(tags, "b")->value);
            if (!b || b->empty()) {
                s.why = "seal syntax error";
                return s;
            }
            s.b = std::move(*b);
            s.ok = true;
            return s;
        }

        async::task<arc::result> arc_verify(string message, verify_options o) {
            arc::result r;
            // rules-lint: ok the program's message, copied at the call, held for the call it awaits
            net::dkim::detail::DkimText text(message.as_string_view());
            MailSplit split = mail_split(text.view);
            vector<ArcSet> sets;
            // rules-lint: ok short: a reason text
            std::string why;
            auto fail = [&](std::string_view w) {
                r.status = status::fail;
                r.reason = string(w);
            };
            if (!arc_gather(split.fields, sets, why)) {
                fail(why);
                co_return r;
            }
            if (sets.empty()) {
                co_return r;   // no chain
            }
            const size_t n = sets.size() - 1;
            // the hops as written, before anything is verified
            vector<ArcSeal> seals;
            seals.push_back(ArcSeal());
            for (size_t i = 1; i <= n; ++i) {
                hop h;
                h.instance = i;
                if (sets[i].as != SIZE_MAX) {
                    ArcSeal s = arc_parse_seal(arc_value(split.fields[sets[i].as]));
                    h.domain = string(s.domain);
                    h.selector = string(s.selector);
                    h.algorithm = string(s.algorithm);
                    h.seal = s.cv;
                    seals.push_back(std::move(s));
                } else {
                    seals.push_back(ArcSeal());
                }
                if (sets[i].aar != SIZE_MAX) {
                    std::string_view v = arc_value(split.fields[sets[i].aar]);
                    size_t semi = v.find(';');
                    std::string payload;
                    for (char c : v.substr(semi + 1)) {
                        if (c != '\r' && c != '\n') {
                            payload += c;
                        }
                    }
                    if (auto a = smtp::authentication_results::parse(string(payload))) {
                        h.results = std::move(*a);
                    }
                }
                r.chain.push_back(std::move(h));
            }
            // §5.2 step 2: every instance 1..N with its three fields
            for (size_t i = 1; i <= n; ++i) {
                if (sets[i].aar == SIZE_MAX || sets[i].ams == SIZE_MAX || sets[i].as == SIZE_MAX) {
                    fail("an instance without its three ARC fields");
                    co_return r;
                }
                if (!seals[i].ok) {
                    fail(seals[i].why);
                    co_return r;
                }
            }
            // step 3: the newest sealer found the chain failed
            if (seals[n].cv == status::fail) {
                fail("the newest seal says cv=fail");
                co_return r;
            }
            // step 4: cv=none for the first, pass for the rest
            for (size_t i = 1; i <= n; ++i) {
                if ((i == 1) != (seals[i].cv == status::none) || (i > 1 && seals[i].cv != status::pass)) {
                    fail("a seal of the wrong cv for its instance");
                    co_return r;
                }
            }
            // the keys asked once, the body hashed once per c= and l=, all
            // within the timeout
            // rules-lint: ok the program's message's ARC sets; lookups bounded by their deadline, held for the call it awaits
            ArcWork w;
            if (o.timeout > duration::zero()) {
                w.deadline = sgcl::clock::now() + o.timeout;
            }
            for (size_t i = 1; i <= n; ++i) {
                dkim::canonicalization bc = dkim::canonicalization::simple;
                uint64_t length = UINT64_MAX;
                if (arc_ams_body(split.fields[sets[i].ams], bc, length) && length != UINT64_MAX) {
                    w.lengths[bc == dkim::canonicalization::relaxed ? 1 : 0].push_back(length);
                }
            }
            // step 5: the newest message signature
            int64_t now = o.at ? o.at->unix_seconds() : time::now().unix_seconds();
            // rules-lint: ok short: a verdict text
            std::string ams = co_await arc_verify_ams(split, sets[n].ams, now, o.dns, w);
            if (!ams.empty()) {
                fail(ams);
                co_return r;
            }
            r.chain[n - 1].signature_valid = true;
            // step 7 before step 6: every seal, the newest first, so that a
            // broken chain fails before the older message signatures are
            // checked (step 6 only says how far back the message is intact);
            // what each seal signs hashed in one pass over the sets
            // rules-lint: ok one hash a set of the program's message, held for the call it awaits
            const std::vector<array<byte, 32>> signed_by = arc_seal_hashes(split.fields, sets, n);
            for (size_t i = n; i >= 1; --i) {
                auto key = co_await arc_key(w, seals[i].selector, seals[i].domain, seals[i].alg, o.dns);
                if (key.status != dkim::status::pass) {
                    fail(std::string("seal ") + std::to_string(i) + ": " + key.why);
                    co_return r;
                }
                if (!arc_verify_digest(key.key, signed_by[i], seals[i].b)) {
                    fail("seal " + std::to_string(i) + " did not verify");
                    co_return r;
                }
            }
            // step 6: the oldest that still verifies (one whose key is not
            // had within the timeout counts as not verifying)
            r.oldest_pass = 0;
            for (size_t i = n - 1; i >= 1; --i) {
                std::string older = co_await arc_verify_ams(split, sets[i].ams, now, o.dns, w);
                if (!older.empty()) {
                    r.oldest_pass = i + 1;
                    break;
                }
                r.chain[i - 1].signature_valid = true;
            }
            r.status = status::pass;
            co_return r;
        }

        std::string arc_folded(std::string_view name, std::string_view value) {
            std::string out(name);
            out += ':';
            size_t col = out.size();
            size_t at = 0;
            while (at < value.size()) {
                size_t sp = value.find(' ', at);
                std::string_view word = value.substr(at, sp == std::string_view::npos ? std::string_view::npos : sp - at);
                at = sp == std::string_view::npos ? value.size() : sp + 1;
                if (word.empty()) {
                    continue;
                }
                if (col + 1 + word.size() > 76 && col > name.size() + 1) {
                    out += "\r\n\t";
                    col = 8;
                } else {
                    out += ' ';
                    ++col;
                }
                out += word;
                col += word.size();
            }
            out += "\r\n";
            return out;
        }

        void arc_append_b(std::string& field, size_t col, const std::string& sig) {
            size_t at = 0;
            while (at < sig.size()) {
                size_t room = col < 76 ? 76 - col : 0;
                if (room < 8) {
                    field += "\r\n\t ";
                    col = 9;
                    room = 76 - col;
                }
                size_t k = std::min(room, sig.size() - at);
                field.append(sig, at, k);
                col += k;
                at += k;
            }
            field += "\r\n";
        }

        expected<string, io::error> arc_seal(std::string_view message, const dkim::signer& sg, const smtp::authentication_results& results, arc::status chain, const seal_options& o) {
            using Access = net::dkim::detail::SignerAccess;
            const auto& st = Access::state(sg);
            net::dkim::detail::DkimText text(message);
            MailSplit split = mail_split(text.view);
            bool has_from = false;
            for (auto& f : split.fields) {
                has_from |= mail_iequal(f.name, "from");
            }
            if (split.malformed || split.fields.empty() || !has_from) {
                return unexpected(net_error(net::errc::malformed_message, "arc seal", string(split.fields.empty() ? "no head" : !has_from ? "no From field" : "a line of the head without a colon")));
            }
            vector<ArcSet> sets;
            std::string why;
            if (!arc_gather(split.fields, sets, why)) {
                return unexpected(net_error(net::errc::malformed_message, "arc seal", string(why)));
            }
            const size_t n = sets.empty() ? 0 : sets.size() - 1;
            if (n >= MaxInstances) {
                return unexpected(net_error(net::errc::malformed_message, "arc seal", string("50 ARC sets already")));
            }
            for (size_t i = 1; i <= n; ++i) {
                if (sets[i].aar == SIZE_MAX || sets[i].ams == SIZE_MAX || sets[i].as == SIZE_MAX) {
                    return unexpected(net_error(net::errc::malformed_message, "arc seal", string("an instance without its three ARC fields")));
                }
            }
            if (n > 0 && chain == status::none) {
                return unexpected(net_error(net::errc::malformed_message, "arc seal", string("a chain of ARC sets sealed with cv=none")));
            }
            const size_t i = n + 1;
            const std::string inst = std::to_string(i);
            const std::string cv = n == 0 ? "none" : chain == status::pass ? "pass" : "fail";
            const auto& b64 = encoding::base64::standard;
            const int64_t t = o.time ? o.time->unix_seconds() : time::now().unix_seconds();
            const char* a = st.alg == dkim::algorithm::rsa_sha256 ? "rsa-sha256" : "ed25519-sha256";

            // the AAR, then the message it is put on
            std::string aar = arc_folded("ARC-Authentication-Results", "i=" + inst + "; " + std::string(results.to_string().as_string_view()));
            std::string with_aar = aar;
            with_aar.append(text.view.data(), text.view.size());
            MailSplit s2 = mail_split(with_aar);

            // the AMS (§4.1.2): DKIM's signature with i= the instance
            uint64_t total = 0;
            auto bh = net::dkim::detail::dkim_body_hash(s2.body, o.body, UINT64_MAX, total);
            vector<std::string_view> wanted;
            if (o.headers.empty()) {
                for (auto nm : net::dkim::detail::DkimDefaultHeaders) {
                    wanted.push_back(nm);
                }
                wanted.push_back("dkim-signature");
            } else {
                wanted.push_back("from");
                for (auto& nm : o.headers) {
                    // the ARC fields never: a later hop's would change what an older signature selects
                    bool arc_field = mail_iequal(nm.as_string_view(), "arc-seal") || mail_iequal(nm.as_string_view(), "arc-message-signature") || mail_iequal(nm.as_string_view(), "arc-authentication-results");
                    if (!mail_iequal(nm.as_string_view(), "from") && !arc_field) {
                        wanted.push_back(nm.as_string_view());
                    }
                }
            }
            vector<std::string> names;
            for (auto nm : wanted) {
                size_t count = 0;
                for (auto& f : s2.fields) {
                    count += mail_iequal(f.name, nm);
                }
                if (count == 0 && o.headers.empty()) {
                    continue;
                }
                if (count == 0 || o.oversign) {
                    ++count;
                }
                for (size_t k = 0; k < count; ++k) {
                    names.push_back(mail_lowered(nm));
                }
            }
            std::string ams = "ARC-Message-Signature:";
            size_t col = ams.size();
            auto put = [&](const std::string& piece) { net::dkim::detail::dkim_fold(ams, col, piece); };
            put("i=" + inst + ";");
            put(std::string("a=") + a + ";");
            put(std::string("c=") + (o.header == dkim::canonicalization::relaxed ? "relaxed" : "simple") + "/" + (o.body == dkim::canonicalization::relaxed ? "relaxed" : "simple") + ";");
            put("d=" + std::string(st.domain.as_string_view()) + ";");
            put("s=" + std::string(st.selector.as_string_view()) + ";");
            put("t=" + std::to_string(t) + ";");
            for (size_t k = 0; k < names.size(); ++k) {
                std::string piece = (k == 0 ? "h=" : "") + names[k] + (k + 1 < names.size() ? ":" : ";");
                if (k == 0) {
                    put(piece);
                    continue;
                }
                if (col + piece.size() > 76) {
                    ams += "\r\n\t";
                    col = 8;
                }
                ams += piece;
                col += piece.size();
            }
            put("bh=" + std::string(b64.encode(span<const byte>(bh.data(), bh.size())).as_string_view()) + ";");
            put("b=");
            vector<std::string_view> hn;
            for (auto& nm : names) {
                hn.push_back(nm);
            }
            auto amh = net::dkim::detail::dkim_head_hash(s2.fields, hn, ams + "\r\n", o.header);
            auto ams_b = Access::sign_digest(sg, amh, "arc seal");
            if (!ams_b) {
                return unexpected(ams_b.error());
            }
            arc_append_b(ams, col, *ams_b);

            // the AS (§4.1.3) over the sets 1..i, the new AAR and AMS among them
            std::string as = "ARC-Seal:";
            col = as.size();
            auto put_as = [&](const std::string& piece) { net::dkim::detail::dkim_fold(as, col, piece); };
            put_as("i=" + inst + ";");
            put_as(std::string("a=") + a + ";");
            put_as("t=" + std::to_string(t) + ";");
            put_as("cv=" + cv + ";");
            put_as("d=" + std::string(st.domain.as_string_view()) + ";");
            put_as("s=" + std::string(st.selector.as_string_view()) + ";");
            put_as("b=");
            std::string all = as + "\r\n" + ams + with_aar;
            MailSplit s3 = mail_split(all);
            vector<ArcSet> sets3;
            if (!arc_gather(s3.fields, sets3, why) || sets3.size() != i + 1) {
                return unexpected(net_error(net::errc::malformed_message, "arc seal", string("the new set does not read back")));
            }
            auto ash = arc_seal_hash(s3.fields, sets3, i, s3.fields[sets3[i].as].raw);
            auto as_b = Access::sign_digest(sg, ash, "arc seal");
            if (!as_b) {
                return unexpected(as_b.error());
            }
            arc_append_b(as, col, *as_b);

            std::string out = as;
            out += ams;
            out += with_aar;
            return string(out);
        }
    }
}

namespace sgcl::inline v1::net::arc {
    string to_string(status s) noexcept {
        switch (s) {
            case status::none: return string("none");
            case status::pass: return string("pass");
            case status::fail: return string("fail");
        }
        return string("none");
    }

    namespace detail {
        bool arc_verify_digest(const net::dkim::detail::DkimPublic& key, const array<byte, 32>& hh, const vector<byte>& b) {
            span<const byte> digest(hh.data(), hh.size());
            return key.rsa ? key.rsa->verify_digest(crypto::hash_id::sha256, digest, b) : key.ed->verify(digest, b);
        }
    }
}

namespace sgcl::inline v1::net::arc {
    async::task<result> async_verify(string message, verify_options o) noexcept {
        return detail::arc_verify(std::move(message), std::move(o));
    }

    expected<string, io::error> seal(string_view message, const dkim::signer& s, const smtp::authentication_results& results, status chain, const seal_options& o) {
        return detail::arc_seal(message, s, results, chain, o);
    }
}
