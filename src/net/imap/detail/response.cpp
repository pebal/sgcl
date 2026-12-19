//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/response.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/syntax.h>
#include <src/net/imap/detail/words.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::imap::detail {
    Status status_of(std::string_view w) noexcept {
        if (iequal(w, "OK")) {
            return Status::ok;
        }
        if (iequal(w, "NO")) {
            return Status::no;
        }
        if (iequal(w, "BAD")) {
            return Status::bad;
        }
        if (iequal(w, "BYE")) {
            return Status::bye;
        }
        if (iequal(w, "PREAUTH")) {
            return Status::preauth;
        }
        return Status::none;
    }

    bool parse_resp_text(Lexer& x, Response& r) noexcept {
        if (x.peek() == '[') {
            x.eat('[');
            r.code = x.atom();
            if (r.code.empty()) {
                return false;
            }
            if (x.eat(' ')) {
                // to the "]" closing the code, past strings and parentheses
                const size_t start = x.position();
                std::string_view s = x.source();
                size_t p = start;
                int depth = 0;
                bool quoted = false;
                while (p < s.size()) {
                    const char c = s[p];
                    if (quoted) {
                        if (c == '\\') {
                            ++p;
                        } else if (c == '"') {
                            quoted = false;
                        }
                    } else if (c == '"') {
                        quoted = true;
                    } else if (c == '(') {
                        ++depth;
                    } else if (c == ')') {
                        --depth;
                    } else if (c == ']' && depth <= 0) {
                        break;
                    }
                    ++p;
                }
                if (p >= s.size()) {
                    return false;
                }
                r.code_data = s.substr(start, p - start);
                x.seek(p);
            }
            if (!x.eat(']')) {
                return false;
            }
            x.eat(' ');
        }
        r.text = x.rest();
        return true;
    }

    bool parse_response(std::string_view s, Response& r) noexcept {
        r = Response();
        Lexer x(s);
        x.set_lenient(true);
        if (x.eat('+')) {
            r.kind = Response::Kind::continuation;
            x.eat(' ');
            r.text = x.rest();
            return true;
        }
        if (x.eat('*')) {
            r.kind = Response::Kind::untagged;
            if (!x.sp()) {
                return false;
            }
            if (x.peek() >= '0' && x.peek() <= '9') {
                if (!x.number32(r.number)) {
                    return false;
                }
                r.numbered = true;
                if (!x.sp()) {
                    return false;
                }
            }
            r.name = x.atom();
            if (r.name.empty()) {
                return false;
            }
            if (!r.numbered) {
                r.status = status_of(r.name);
                if (r.status != Status::none) {
                    if (!x.eat(' ')) {
                        r.text = {};
                        return x.at_end();
                    }
                    return parse_resp_text(x, r);
                }
            }
            x.eat(' ');
            r.data_at = x.position();
            return true;
        }
        r.kind = Response::Kind::tagged;
        r.tag = x.run(tag_char);
        if (r.tag.empty() || !x.sp()) {
            return false;
        }
        r.status = status_of(x.atom());
        if (r.status != Status::ok && r.status != Status::no && r.status != Status::bad) {
            return false;
        }
        if (!x.eat(' ')) {
            return x.at_end();
        }
        return parse_resp_text(x, r);
    }

    bool parse_nstring_into(Lexer& x, string& out, std::string& scratch) {
        std::string_view v;
        bool has;
        if (!x.nstring(v, has, scratch)) {
            return false;
        }
        out = has ? str(v) : string();
        return true;
    }

    bool parse_address_list(Lexer& x, vector<address>& out, std::string& scratch) {
        if (x.word("NIL")) {
            return true;
        }
        if (!x.eat('(')) {
            return false;
        }
        while (!x.eat(')')) {
            x.eat(' ');
            if (!x.eat('(')) {
                return false;
            }
            std::string_view parts[4];
            bool has[4];
            std::string keep[4];
            for (int i = 0; i < 4; ++i) {
                if (i && !x.sp()) {
                    return false;
                }
                if (!x.nstring(parts[i], has[i], scratch)) {
                    return false;
                }
                keep[i] = std::string(parts[i]);
            }
            if (!x.eat(')')) {
                return false;
            }
            if (!has[3]) {
                continue;   // a group's start (host NIL, mailbox its name) or end: flattened
            }
            address a;
            a.name = has[0] ? str(decode_words(keep[0])) : string();
            a.mailbox = has[2] ? str(keep[2]) : string();
            a.host = str(keep[3]);
            out.push_back(a);
        }
        return true;
    }

    bool parse_envelope(Lexer& x, envelope& e, std::string& scratch) {
        if (!x.eat('(')) {
            return false;
        }
        string date, subject;
        if (!parse_nstring_into(x, date, scratch) || !x.sp() || !parse_nstring_into(x, subject, scratch)) {
            return false;
        }
        e.date = date;
        e.subject = str(decode_words(subject.as_string_view()));
        vector<address>* lists[6] = {&e.from, &e.sender, &e.reply_to, &e.to, &e.cc, &e.bcc};
        for (auto* l : lists) {
            if (!x.sp() || !parse_address_list(x, *l, scratch)) {
                return false;
            }
        }
        if (!x.sp() || !parse_nstring_into(x, e.in_reply_to, scratch) || !x.sp() || !parse_nstring_into(x, e.message_id, scratch)) {
            return false;
        }
        return x.eat(')');
    }

    bool parse_params(Lexer& x, vector<pair<string, string>>& out, std::string& scratch) {
        if (x.word("NIL")) {
            return true;
        }
        if (!x.eat('(')) {
            return false;
        }
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view k, v;
            if (!x.string(k, scratch)) {
                return false;
            }
            string key = str(to_lower(k));
            if (!x.sp() || !x.string(v, scratch)) {
                return false;
            }
            out.push_back(pair<string, string>(key, str(decode_words(v))));
        }
        return true;
    }

    std::string child_part(const string& prefix, size_t i) {
        std::string p(prefix.as_string_view());
        if (!p.empty()) {
            p += '.';
        }
        p += std::to_string(i);
        return p;
    }

    bool parse_body_ext_tail(Lexer& x, body_structure& b, std::string& scratch) {
        if (!x.eat(' ')) {
            return true;
        }
        // disposition
        if (!x.word("NIL")) {
            if (!x.eat('(')) {
                return false;
            }
            std::string_view d;
            if (!x.string(d, scratch)) {
                return false;
            }
            b.disposition = str(to_lower(d));
            if (!x.sp() || !parse_params(x, b.disposition_parameters, scratch) || !x.eat(')')) {
                return false;
            }
        }
        if (!x.eat(' ')) {
            return true;
        }
        // language
        if (x.peek() == '(') {
            x.eat('(');
            bool first = true;
            while (!x.eat(')')) {
                if (!first && !x.sp()) {
                    return false;
                }
                first = false;
                std::string_view l;
                if (!x.string(l, scratch)) {
                    return false;
                }
                b.language.push_back(str(l));
            }
        } else {
            std::string_view l;
            bool has;
            if (!x.nstring(l, has, scratch)) {
                return false;
            }
            if (has) {
                b.language.push_back(str(l));
            }
        }
        if (!x.eat(' ')) {
            return true;
        }
        if (!parse_nstring_into(x, b.location, scratch)) {
            return false;
        }
        while (x.eat(' ')) {
            if (!x.skip_value()) {
                return false;
            }
        }
        return true;
    }

    namespace {
        // A body of a part that holds no parts, past its "(", up to its
        // size: type, subtype, parameters, id, description, encoding
        bool body_fields(Lexer& x, body_structure& b, const string& prefix, bool top, std::string& scratch) {
            b.part = top ? string("1") : prefix;
            std::string_view t, sub;
            if (!x.string(t, scratch)) {
                return false;
            }
            b.type = str(to_lower(t));
            if (!x.sp() || !x.string(sub, scratch)) {
                return false;
            }
            b.subtype = str(to_lower(sub));
            if (!x.sp() || !parse_params(x, b.parameters, scratch) || !x.sp() || !parse_nstring_into(x, b.id, scratch) || !x.sp()) {
                return false;
            }
            string desc;
            if (!parse_nstring_into(x, desc, scratch) || !x.sp()) {
                return false;
            }
            b.description = str(decode_words(desc.as_string_view()));
            std::string_view enc;
            bool has_enc;
            if (!x.nstring(enc, has_enc, scratch) || !x.sp()) {
                return false;
            }
            b.encoding = has_enc ? str(to_lower(enc)) : string("7bit");
            return x.number(b.size);
        }

        // The end of a body of one part: body-ext-1part (md5, then the
        // rest), then ")"
        bool body_end(Lexer& x, body_structure& b, std::string& scratch) {
            if (x.eat(' ')) {
                if (!parse_nstring_into(x, b.md5, scratch) || !parse_body_ext_tail(x, b, scratch)) {
                    return false;
                }
            }
            return x.eat(')');
        }

        // The end of a multipart's body, after its parts: the subtype,
        // body-ext-mpart, ")"
        bool multipart_end(Lexer& x, body_structure& b, std::string& scratch) {
            std::string_view sub;
            if (!x.string(sub, scratch)) {
                return false;
            }
            b.subtype = str(to_lower(sub));
            if (x.eat(' ')) {
                if (!parse_params(x, b.parameters, scratch) || !parse_body_ext_tail(x, b, scratch)) {
                    return false;
                }
            }
            return x.eat(')');
        }

        // A body whose parts are being read: a multipart, or a message
        // whose message is. Plain: the body itself is the last part of the
        // body open around it (the first: the output), and its parts'
        // section prefix the first prefix_end bytes of the walk's path
        struct BodyOpen {
            size_t next;          // a multipart's next part's number
            size_t prefix_end;
            int depth;
            bool message;
        };

        // The path's prefix of the parts of p, then ".n" (or "n" for none)
        void child_path(std::string& path, size_t prefix_end, size_t n) {
            path.resize(prefix_end);
            if (prefix_end != 0) {
                path += '.';
            }
            path += std::to_string(n);
        }
    }

    // A server's BODY or BODYSTRUCTURE, 50 bodies deep: a loop over the
    // bodies open (multiparts, messages), not a call a level (DESIGN 545,
    // 1213); each body is read in its place in out's tree, a frame holds
    // its part's number and where its prefix ends in one path, no copy
    bool parse_body(Lexer& x, body_structure& out, const string& prefix, bool top, std::string& scratch, int depth) {
        sgcl::detail::SmallVector<BodyOpen, 8> open;
        std::string path(prefix.as_string_view());   // the body to read next: its prefix, whether it is the top, its depth
        bool at_top = top;
        int at_depth = depth;
        // the body open k levels below out (out itself for 0): the last part
        // of each one above it, found from out (50 steps at most)
        auto node = [&](size_t k) -> body_structure& {
            body_structure* n = &out;
            for (size_t i = 0; i < k; ++i) {
                n = &n->parts[n->parts.size() - 1];
            }
            return *n;
        };
        for (;;) {
            if (at_depth > 50 || !x.eat('(')) {
                return false;
            }
            if (!open.empty()) {
                node(open.size() - 1).parts.push_back(body_structure());   // the body's place: the last part of the one open around it
            }
            body_structure& b = node(open.size());
            if (x.peek() == '(') {
                // multipart: the parts, then the subtype
                b.type = string("multipart");
                b.part = string(path);
                open.push_back({1, path.size(), at_depth, false});
                child_path(path, path.size(), 1);
                at_top = false;
                ++at_depth;
                continue;
            }
            if (!body_fields(x, b, string(path), at_top, scratch)) {
                return false;
            }
            const bool message = b.type == "message" && (b.subtype == "rfc822" || b.subtype == "global");
            if (message && x.peek() == ' ') {
                const size_t at = x.position();
                x.eat(' ');
                if (x.peek() == '(') {
                    envelope e;
                    if (!parse_envelope(x, e, scratch) || !x.sp()) {
                        return false;
                    }
                    b.envelope = e;
                    if (at_top) {
                        path = "1";
                    }
                    open.push_back({1, path.size(), at_depth, true});
                    at_top = false;
                    ++at_depth;
                    continue;
                }
                x.seek(at);
            } else if (b.type == "text") {
                if (!x.sp() || !x.number(b.lines)) {
                    return false;
                }
            }
            if (!body_end(x, b, scratch)) {
                return false;
            }
            // a body read: the bodies open around it go on or end
            for (;;) {
                if (open.empty()) {
                    return true;
                }
                const BodyOpen o = open[open.size() - 1];
                body_structure& p = node(open.size() - 1);
                if (o.message) {
                    body_structure& inner = p.parts[p.parts.size() - 1];
                    if (!inner.is_multipart()) {
                        child_path(path, o.prefix_end, 1);
                        inner.part = string(path);
                    }
                    open.resize(open.size() - 1);
                    if (!x.sp() || !x.number(p.lines) || !body_end(x, p, scratch)) {
                        return false;
                    }
                    continue;
                }
                x.eat(' ');
                if (x.peek() == '(') {
                    open[open.size() - 1].next = o.next + 1;
                    child_path(path, o.prefix_end, o.next + 1);
                    at_top = false;
                    at_depth = o.depth + 1;
                    break;   // the multipart's next part
                }
                open.resize(open.size() - 1);
                if (!multipart_end(x, p, scratch)) {
                    return false;
                }
            }
        }
    }

    bool parse_fetch(Lexer& x, message& m, std::string& scratch) {
        if (!x.eat('(')) {
            return false;
        }
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view name = x.run([](unsigned char c) { return atom_char(c) && c != '['; });
            if (name.empty()) {
                return false;
            }
            if (iequal(name, "UID")) {
                if (!x.sp() || !x.nz_number(m.uid)) {
                    return false;
                }
            } else if (iequal(name, "FLAGS")) {
                m.flags = vector<string>();
                if (!x.sp() || !parse_flag_list(x, m.flags)) {
                    return false;
                }
            } else if (iequal(name, "INTERNALDATE")) {
                std::string_view d;
                DateTime t;
                if (!x.sp() || !x.string(d, scratch) || !parse_date_time(d, t)) {
                    return false;
                }
                m.internal_date = time::datetime::from_unix(t.unix_seconds, time::zone::fixed(duration(std::chrono::minutes(t.offset))));
            } else if (iequal(name, "RFC822.SIZE")) {
                if (!x.sp() || !x.number(m.size)) {
                    return false;
                }
            } else if (iequal(name, "MODSEQ")) {
                if (!x.sp() || !x.eat('(') || !x.number(m.modseq) || !x.eat(')')) {
                    return false;
                }
            } else if (iequal(name, "ENVELOPE")) {
                envelope e;
                if (!x.sp() || !parse_envelope(x, e, scratch)) {
                    return false;
                }
                m.envelope = e;
            } else if (iequal(name, "BODYSTRUCTURE") || (iequal(name, "BODY") && x.peek() == ' ')) {
                body_structure b;
                if (!x.sp() || !parse_body(x, b, string(), true, scratch, 0)) {
                    return false;
                }
                m.body_structure = b;
            } else if (iequal(name, "BODY") || iequal(name, "BINARY") || iequal(name, "BINARY.SIZE")) {
                std::string_view sec;
                if (!section_text(x, sec)) {
                    return false;
                }
                if (x.eat('<')) {
                    uint64_t origin;
                    if (!x.number(origin) || !x.eat('>')) {
                        return false;
                    }
                }
                if (!x.sp()) {
                    return false;
                }
                if (iequal(name, "BINARY.SIZE")) {
                    uint64_t n;
                    if (!x.number(n)) {
                        return false;
                    }
                    m.binary_sizes.push_back(pair<string, uint64_t>(str(sec), n));
                    continue;
                }
                std::string_view v;
                bool has;
                if (!x.nstring(v, has, scratch)) {
                    return false;
                }
                m.sections.push_back(pair<string, string>(str(sec), has ? str(v) : string()));
            } else if (iequal(name, "RFC822") || iequal(name, "RFC822.HEADER") || iequal(name, "RFC822.TEXT")) {
                std::string_view v;
                bool has;
                if (!x.sp() || !x.nstring(v, has, scratch)) {
                    return false;
                }
                const char* key = iequal(name, "RFC822") ? "" : iequal(name, "RFC822.HEADER") ? "HEADER" : "TEXT";
                m.sections.push_back(pair<string, string>(string(key), has ? str(v) : string()));
            } else {
                // an item of an extension this side does not read
                if (x.peek() == '[') {
                    std::string_view sec;
                    if (!section_text(x, sec)) {
                        return false;
                    }
                }
                if (!x.sp() || !x.skip_value()) {
                    return false;
                }
            }
        }
        return true;
    }

    string mailbox_name(std::string_view raw, bool utf8) {
        if (!utf8) {
            std::string out;
            if (utf7_decode(raw, out)) {
                return str(out);
            }
        }
        if (iequal(raw, "INBOX")) {
            return string("INBOX");
        }
        return str(raw);
    }

    bool parse_list(Lexer& x, list_entry& e, bool utf8, std::string& scratch) {
        if (!parse_flag_list(x, e.attributes) || !x.sp()) {
            return false;
        }
        if (x.word("NIL")) {
            e.delimiter = 0;
        } else {
            std::string_view d;
            if (!x.string(d, scratch) || d.size() != 1) {
                return false;
            }
            e.delimiter = d[0];
        }
        std::string_view name;
        if (!x.sp() || !x.astring(name, scratch)) {
            return false;
        }
        e.name = mailbox_name(name, utf8);
        if (x.eat(' ')) {
            // mbox-list-extended: "(" [item *(SP item)] ")": CHILDINFO, OLDNAME
            if (!x.skip_value()) {
                return false;
            }
        }
        return x.at_end();
    }

    bool parse_status_items(Lexer& x, status& s) {
        if (!x.eat('(')) {
            return false;
        }
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view k = x.atom();
            uint64_t v;
            if (k.empty() || !x.sp() || !x.number(v)) {
                return false;
            }
            if (iequal(k, "MESSAGES")) {
                s.messages = uint32_t(v);
            } else if (iequal(k, "RECENT")) {
                s.recent = uint32_t(v);
            } else if (iequal(k, "UIDNEXT")) {
                s.uid_next = uint32_t(v);
            } else if (iequal(k, "UIDVALIDITY")) {
                s.uid_validity = uint32_t(v);
            } else if (iequal(k, "UNSEEN")) {
                s.unseen = uint32_t(v);
            } else if (iequal(k, "DELETED")) {
                s.deleted = uint32_t(v);
            } else if (iequal(k, "SIZE")) {
                s.size = v;
            } else if (iequal(k, "HIGHESTMODSEQ")) {
                s.highest_modseq = v;
            }
        }
        return true;
    }

    bool parse_status(Lexer& x, string& name, status& s, bool utf8, std::string& scratch) {
        std::string_view n;
        if (!x.astring(n, scratch) || !x.sp()) {
            return false;
        }
        name = mailbox_name(n, utf8);
        return parse_status_items(x, s);
    }

    bool parse_numbers(Lexer& x, vector<uint32_t>& out, uint64_t& modseq) {
        while (!x.at_end()) {
            if (x.peek() == '(') {
                if (!x.eat('(') || !x.word("MODSEQ") || !x.sp() || !x.number(modseq) || !x.eat(')')) {
                    return false;
                }
                break;
            }
            uint32_t n;
            if (!x.nz_number(n)) {
                return false;
            }
            out.push_back(n);
            if (!x.eat(' ')) {
                break;
            }
            while (x.eat(' ')) {
            }
        }
        return x.at_end();
    }

    bool parse_esearch(Lexer& x, Esearch& e, std::string& scratch) {
        if (x.peek() == '(') {
            std::string_view t;
            if (!x.eat('(') || !x.word("TAG") || !x.sp() || !x.string(t, scratch) || !x.eat(')')) {
                return false;
            }
            e.tag = str(t);
            x.eat(' ');
        }
        if (x.word("UID")) {
            e.uid = true;
            x.eat(' ');
        }
        while (!x.at_end()) {
            std::string_view k = x.atom();
            if (k.empty() || !x.sp()) {
                return false;
            }
            if (iequal(k, "MIN")) {
                if (!x.number32(e.min)) {
                    return false;
                }
            } else if (iequal(k, "MAX")) {
                if (!x.number32(e.max)) {
                    return false;
                }
            } else if (iequal(k, "COUNT")) {
                if (!x.number32(e.count)) {
                    return false;
                }
                e.has_count = true;
            } else if (iequal(k, "ALL")) {
                if (!SequenceAccess::read(e.all, x)) {
                    return false;
                }
            } else if (iequal(k, "MODSEQ")) {
                if (!x.number(e.modseq)) {
                    return false;
                }
            } else if (!x.skip_value()) {
                return false;
            }
            if (!x.eat(' ')) {
                break;
            }
        }
        return x.at_end();
    }

    bool parse_vanished(Lexer& x, bool& earlier, sequence_set& uids) {
        earlier = false;
        if (x.peek() == '(') {
            if (!x.eat('(') || !x.word("EARLIER") || !x.eat(')') || !x.sp()) {
                return false;
            }
            earlier = true;
        }
        return SequenceAccess::read(uids, x) && x.at_end();
    }

    bool parse_namespace_list(Lexer& x, vector<namespace_entry>& out, std::string& scratch) {
        if (x.word("NIL")) {
            return true;
        }
        if (!x.eat('(')) {
            return false;
        }
        while (!x.eat(')')) {
            if (!x.eat('(')) {
                return false;
            }
            namespace_entry e;
            std::string_view p;
            if (!x.string(p, scratch) || !x.sp()) {
                return false;
            }
            e.prefix = str(p);
            if (x.word("NIL")) {
                e.delimiter = 0;
            } else {
                std::string_view d;
                if (!x.string(d, scratch) || d.size() != 1) {
                    return false;
                }
                e.delimiter = d[0];
            }
            while (x.eat(' ')) {
                if (!x.skip_value()) {
                    return false;
                }
            }
            if (!x.eat(')')) {
                return false;
            }
            out.push_back(e);
        }
        return true;
    }

    bool parse_quota(Lexer& x, quota& q, std::string& scratch) {
        std::string_view root;
        if (!x.astring(root, scratch) || !x.sp() || !x.eat('(')) {
            return false;
        }
        q.root = str(root);
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view k = x.atom();
            uint64_t used, limit;
            if (k.empty() || !x.sp() || !x.number(used) || !x.sp() || !x.number(limit)) {
                return false;
            }
            if (iequal(k, "STORAGE")) {
                q.storage_used = used;
                q.storage_limit = limit;
            } else if (iequal(k, "MESSAGE")) {
                q.messages_used = used;
                q.messages_limit = limit;
            }
        }
        return true;
    }

    bool parse_id(Lexer& x, vector<pair<string, string>>& out, std::string& scratch) {
        if (x.word("NIL")) {
            return true;
        }
        if (!x.eat('(')) {
            return false;
        }
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view k;
            if (!x.string(k, scratch)) {
                return false;
            }
            string key = str(k);
            string v;
            if (!x.sp() || !parse_nstring_into(x, v, scratch)) {
                return false;
            }
            out.push_back(pair<string, string>(key, v));
        }
        return true;
    }

    namespace {
        // A thread list being read: its nested threads so far, where its
        // chain's numbers begin in the call's list of them, the depth under
        // its chain, its nesting
        struct ThreadOpen {
            vector<thread> nested;
            size_t members_at = 0;
            size_t below = 0;
            int nesting = 0;
        };

        void too_deep_set(bool* too_deep) noexcept {
            if (too_deep) {
                *too_deep = true;
            }
        }
    }

    // A thread list, 200 lists and MaxThreadDepth members deep: a loop over
    // the lists open, not a call a level (DESIGN 545, 1213); the chains'
    // numbers in one list of the call, each frame an offset into it
    bool parse_thread_list(Lexer& x, thread& node, size_t depth, int nesting, bool* too_deep) {
        vector<ThreadOpen> open;
        std::vector<uint32_t> members;   // the chains of the lists open, outermost first
        size_t at_depth = depth;         // the list to read next: the depth above it, its nesting
        int at_nesting = nesting;
        for (;;) {
            if (at_nesting > 200) {
                too_deep_set(too_deep);
                return false;
            }
            if (!x.eat('(')) {
                return false;
            }
            // the chain as a list of numbers, then the nested threads
            const size_t members_at = members.size();
            while (x.peek() >= '0' && x.peek() <= '9') {
                uint32_t n;
                if (!x.nz_number(n)) {
                    return false;
                }
                members.push_back(n);
                x.eat(' ');
            }
            const size_t chain = members.size() - members_at;
            if (at_depth + chain > MaxThreadDepth) {
                too_deep_set(too_deep);
                return false;   // checked once a chain (its numbers are bounded by the line's 1 MiB)
            }
            // the nested lists hang under the chain's last member (or under a
            // node of their own, uid 0, when there is no chain)
            open.push_back(ThreadOpen());
            open.back().members_at = members_at;
            open.back().below = at_depth + std::max<size_t>(chain, 1);
            open.back().nesting = at_nesting;
            for (;;) {
                ThreadOpen& o = open.back();
                if (x.peek() == '(') {
                    at_depth = o.below;
                    at_nesting = o.nesting + 1;
                    break;   // a nested list
                }
                const size_t n = members.size() - o.members_at;
                if (!x.eat(')') || (n == 0 && o.nested.empty())) {
                    return false;
                }
                // built from the end of the chain, each node moved into its
                // parent (a copy of the chain so far at each step was O(n²))
                thread tail;
                if (n == 0) {
                    tail.children = std::move(o.nested);
                } else {
                    tail.uid = members.back();
                    tail.children = std::move(o.nested);
                    for (size_t i = n - 1; i-- > 0;) {
                        thread parent;
                        parent.uid = members[o.members_at + i];
                        parent.children.push_back(std::move(tail));
                        tail = std::move(parent);
                    }
                }
                members.resize(o.members_at);
                open.pop_back();
                if (open.empty()) {
                    node = std::move(tail);
                    return true;
                }
                open.back().nested.push_back(std::move(tail));
                x.eat(' ');
            }
        }
    }

    bool parse_threads(Lexer& x, vector<thread>& out, bool* too_deep) {
        while (x.peek() == '(') {
            thread t;
            if (!parse_thread_list(x, t, 0, 0, too_deep)) {
                return false;
            }
            out.push_back(std::move(t));
            x.eat(' ');
        }
        return x.at_end();
    }

    bool count_numbers(const sequence_set& s, uint64_t& n) noexcept {
        n = 0;
        for (auto [a, b] : s.ranges()) {
            if (a == 0 || b == 0) {
                return false;
            }
            n += uint64_t(a > b ? a - b : b - a) + 1;
        }
        return true;
    }

    bool bounded_numbers(const sequence_set& s, uint64_t most, vector<uint32_t>& out) {
        std::vector<pair<uint32_t, uint32_t>> ranges;
        for (auto [a, b] : s.ranges()) {
            if (a == 0 || b == 0) {
                return false;
            }
            ranges.emplace_back(std::min(a, b), std::max(a, b));
        }
        std::sort(ranges.begin(), ranges.end());
        uint64_t total = 0;
        uint64_t covered = 0;   // the numbers below this are counted
        for (auto [a, b] : ranges) {
            const uint64_t from = std::max<uint64_t>(a, covered);
            if (uint64_t(b) + 1 > from) {
                total += uint64_t(b) + 1 - from;
                covered = uint64_t(b) + 1;
            }
            if (total > most) {
                return false;
            }
        }
        out.reserve(out.size() + size_t(total));
        covered = 0;
        for (auto [a, b] : ranges) {
            for (uint64_t v = std::max<uint64_t>(a, covered); v <= b; ++v) {
                out.push_back(uint32_t(v));
            }
            covered = std::max<uint64_t>(covered, uint64_t(b) + 1);
        }
        return true;
    }

    namespace {
        using Ranges = std::vector<pair<uint32_t, uint32_t>>;

        // The ranges sorted and joined (overlapping and adjacent ones
        // made one); false for a "*", and for a repeat when `distinct`
        bool joined_ranges(const sequence_set& s, bool distinct, Ranges& out) {
            out.clear();
            for (auto [a, b] : s.ranges()) {
                if (a == 0 || b == 0) {
                    return false;
                }
                out.emplace_back(std::min(a, b), std::max(a, b));
            }
            if (!std::is_sorted(out.begin(), out.end())) {   // a server's set is most often in order already
                std::sort(out.begin(), out.end());
            }
            size_t n = 0;
            for (const auto& r : out) {
                if (n && uint64_t(r.first) <= uint64_t(out[n - 1].second) + 1) {
                    if (distinct && r.first <= out[n - 1].second) {
                        return false;
                    }
                    out[n - 1].second = std::max(out[n - 1].second, r.second);
                } else {
                    out[n++] = r;
                }
            }
            out.resize(n);
            return true;
        }
    }

    bool within_known(const sequence_set& answer, const KnownUids& k) {
        Ranges a;
        if (!joined_ranges(answer, k.distinct, a)) {
            return false;
        }
        if (k.uid_next) {
            uint64_t past = 0;   // the UIDs at or past UIDNEXT: only the messages come since have them
            for (auto [lo, hi] : a) {
                if (hi >= k.uid_next) {
                    past += uint64_t(hi) - std::max(lo, k.uid_next) + 1;
                }
            }
            if (past > k.arrivals) {
                return false;
            }
        }
        if (!k.named || k.named->is_saved()) {
            return true;
        }
        for (auto [x, y] : k.named->ranges()) {
            if (x == 0 || y == 0) {
                return true;   // "*", the highest UID: any (those past UIDNEXT counted above)
            }
        }
        Ranges b;
        joined_ranges(*k.named, false, b);
        size_t j = 0;
        for (auto [lo, hi] : a) {
            while (j < b.size() && b[j].second < lo) {
                ++j;
            }
            if (j == b.size() || b[j].first > lo || b[j].second < hi) {
                return false;   // a UID the command did not name
            }
        }
        return true;
    }

    namespace {
        // The numbers of a set's ranges, in their order, each range
        // ascending: for a set count_numbers took (no "*"), into room the
        // caller reserved from that count
        void expand_ranges(const sequence_set& s, vector<uint32_t>& out) {
            for (auto [a, b] : s.ranges()) {
                for (uint64_t n = std::min(a, b); n <= std::max(a, b); ++n) {
                    out.push_back(uint32_t(n));
                }
            }
        }
    }

    namespace {
        bool parse_copyuid_within(std::string_view data, copy_result& r, uint64_t most, const KnownUids* known) {
            r = copy_result();
            Lexer x(data);
            uint32_t validity = 0;
            sequence_set from, to;
            if (!x.nz_number(validity) || !x.sp() || !SequenceAccess::read(from, x) || !x.sp() || !SequenceAccess::read(to, x) || !x.at_end()) {
                return false;
            }
            uint64_t n_from = 0, n_to = 0;
            if (!count_numbers(from, n_from) || !count_numbers(to, n_to) || n_from != n_to || n_from > most || (known && !within_known(from, *known))) {
                return false;
            }
            // the sets kept as written (DESIGN 596): ranges, 8 bytes each
            // and each from at least two bytes of the line, the pairs in
            // their order (RFC 4315 §3; the reader stores "3:1" as 1:3, and
            // count_numbers refused a "*"); never expanded here, so a
            // "1:4294967295" costs a range, not 32 GiB
            r.uid_validity = validity;
            r.source = std::move(from);
            r.destination = std::move(to);
            return true;
        }
    }

    bool parse_copyuid(std::string_view data, copy_result& r, uint64_t most) {
        return parse_copyuid_within(data, r, most, nullptr);
    }

    bool parse_copyuid(std::string_view data, copy_result& r, uint64_t most, const KnownUids& known) {
        return parse_copyuid_within(data, r, most, &known);
    }

    bool parse_appenduid(std::string_view data, uint32_t& validity, vector<uint32_t>& uids, uint64_t most) {
        Lexer x(data);
        sequence_set s;
        uint64_t n_all = 0;
        if (!x.nz_number(validity) || !x.sp() || !SequenceAccess::read(s, x) || !x.at_end() || !count_numbers(s, n_all) || n_all > most) {
            return false;
        }
        uids.reserve(uids.size() + size_t(n_all));
        expand_ranges(s, uids);
        return true;
    }

    void parse_capabilities(std::string_view data, std::vector<std::string>& out) {
        out.clear();
        size_t i = 0;
        while (i < data.size()) {
            while (i < data.size() && data[i] == ' ') {
                ++i;
            }
            size_t j = i;
            while (j < data.size() && data[j] != ' ') {
                ++j;
            }
            if (j > i) {
                out.push_back(to_upper(data.substr(i, j - i)));
            }
            i = j;
        }
    }
}
