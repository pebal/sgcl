//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The server's search keys and its view of a message, on any bytes
// (detail/search.h, detail/mime.h). The input is search keys, a NUL, and a
// message; the keys are read and judged against the message (as three
// messages of different flags, sizes and dates), the message's structure
// taken apart, its ENVELOPE and BODYSTRUCTURE written, sections asked for,
// SORT's information and THREAD's algorithms run over copies of it. What
// must hold:
//   - never a crash, every loop ends;
//   - keys that read judge every message without needing more than the
//     message gives (a NOT of what matched does not match);
//   - the ENVELOPE, BODY and BODYSTRUCTURE written read back by the client's
//     parser, the numbers of the parts within the message;
//   - a section's octets lie within the message (their size at most its
//     size, plus the CRLF of HEADER.FIELDS);
//   - every message in a THREAD's answer once;
//   - the walks that became loops in package 1213 (the keys' reading and
//     judging, the parts' reading, BODYSTRUCTURE written, the text a search
//     reads, a server's BODYSTRUCTURE and THREAD read by the client, the
//     keys' bytes taken as those) answer as the calls a level they were,
//     copied below from 7a884e739 (namespace old), the same trees, bytes and
//     verdicts.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/imap/fuzz/imap_search_fuzz.cpp)
// or replayed by the library's own driver.
#include <sgcl/net/imap/imap.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/mime.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The walks as they were before package 1213, calls a level (7a884e739)
namespace sgcl::inline v1::net::imap::detail::old {
        template<class S>
        bool parse_search_key(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch, int depth);

        template<class S>
        bool parse_search_keys(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch, int depth) {
            // keys separated by spaces, to the end or a ")"
            k.op = SearchKey::Op::and_;
            for (;;) {
                auto child = std::make_unique<SearchKey>();
                if (!old::parse_search_key(x, *child, sp, scratch, depth + 1)) {
                    return false;
                }
                k.children.push_back(std::move(child));
                if (k.children.size() > 10000) {
                    return false;
                }
                if (x.at_end() || x.peek() == ')') {
                    break;
                }
                if (!x.sp()) {
                    return false;
                }
            }
            return true;
        }

        template<class S>
        bool parse_search_key(Lexer& x, SearchKey& k, SearchParse& sp, S& scratch, int depth) {
            if (depth > 100) {
                return false;
            }
            using Op = SearchKey::Op;
            auto string_arg = [&](std::string& out) {
                std::string_view v;
                if (!x.sp() || !x.astring(v, scratch)) {
                    return false;
                }
                out = search_string(v, sp);
                return true;
            };
            auto date_arg = [&](uint64_t& out) {
                std::string_view v;
                if (!x.sp()) {
                    return false;
                }
                if (x.peek() == '"') {
                    if (!x.string(v, scratch)) {
                        return false;
                    }
                } else {
                    v = x.atom();
                }
                int64_t days;
                if (!parse_date(v, days)) {
                    return false;
                }
                out = uint64_t(days);
                return true;
            };
            auto text_key = [&](Op op, const char* header) {
                k.op = op;
                if (header) {
                    k.arg = header;
                }
                if (!string_arg(k.value)) {
                    return false;
                }
                k.needle = std::make_unique<Needle>(k.value);
                sp.needs_content = true;
                return true;
            };
            const char c = x.peek();
            if (c == '(') {
                x.eat('(');
                if (!old::parse_search_keys(x, k, sp, scratch, depth)) {
                    return false;
                }
                return x.eat(')');
            }
            if ((c >= '0' && c <= '9') || c == '*' || c == '$') {
                if (x.eat('$')) {
                    k.op = Op::saved;
                    sp.uses_saved = true;
                    return true;
                }
                k.op = Op::numbers;
                return k.read_set(x);
            }
            std::string_view w = x.atom();
            if (w.empty()) {
                return false;
            }
            std::string u = to_upper(w);
            if (u == "ALL") {
                k.op = Op::all;
            } else if (u == "ANSWERED" || u == "DELETED" || u == "DRAFT" || u == "FLAGGED" || u == "SEEN") {
                k.op = Op::flags_set;
                k.flags = system_flag("\\" + u);
            } else if (u == "UNANSWERED" || u == "UNDELETED" || u == "UNDRAFT" || u == "UNFLAGGED" || u == "UNSEEN") {
                k.op = Op::flags_unset;
                k.flags = system_flag("\\" + u.substr(2));
            } else if (u == "KEYWORD" || u == "UNKEYWORD") {
                std::string_view f;
                if (!x.sp() || !x.flag(f)) {
                    return false;
                }
                const uint8_t sys = system_flag(f);
                if (sys) {
                    k.op = u == "KEYWORD" ? Op::flags_set : Op::flags_unset;
                    k.flags = sys;
                } else {
                    k.op = u == "KEYWORD" ? Op::keyword : Op::unkeyword;
                    k.arg = std::string(f);
                }
            } else if (u == "BCC" || u == "CC" || u == "FROM" || u == "TO" || u == "SUBJECT") {
                return text_key(Op::header, u == "BCC" ? "bcc" : u == "CC" ? "cc" : u == "FROM" ? "from" : u == "TO" ? "to" : "subject");
            } else if (u == "HEADER") {
                std::string_view f;
                if (!x.sp() || !x.astring(f, scratch)) {
                    return false;
                }
                k.arg = to_lower(f);
                return text_key(Op::header, nullptr);
            } else if (u == "BODY") {
                return text_key(Op::body, nullptr);
            } else if (u == "TEXT") {
                return text_key(Op::text, nullptr);
            } else if (u == "BEFORE" || u == "ON" || u == "SINCE") {
                k.op = u == "BEFORE" ? Op::before : u == "ON" ? Op::on : Op::since;
                return date_arg(k.number);
            } else if (u == "SENTBEFORE" || u == "SENTON" || u == "SENTSINCE") {
                k.op = u == "SENTBEFORE" ? Op::sent_before : u == "SENTON" ? Op::sent_on : Op::sent_since;
                sp.needs_content = true;
                return date_arg(k.number);
            } else if (u == "LARGER" || u == "SMALLER") {
                k.op = u == "LARGER" ? Op::larger : Op::smaller;
                return x.sp() && x.number(k.number);
            } else if (u == "OLDER" || u == "YOUNGER") {
                k.op = u == "OLDER" ? Op::older : Op::younger;
                return x.sp() && x.number(k.number) && k.number > 0;
            } else if (u == "UID") {
                k.op = Op::uids;
                if (!x.sp()) {
                    return false;
                }
                if (x.eat('$')) {
                    k.op = Op::saved;
                    k.flags = 1;   // the saved set as UIDs
                    sp.uses_saved = true;
                    return true;
                }
                return k.read_set(x);
            } else if (u == "NOT") {
                k.op = Op::not_;
                auto child = std::make_unique<SearchKey>();
                if (!x.sp() || !old::parse_search_key(x, *child, sp, scratch, depth + 1)) {
                    return false;
                }
                k.children.push_back(std::move(child));
            } else if (u == "OR") {
                k.op = Op::or_;
                for (int i = 0; i < 2; ++i) {
                    auto child = std::make_unique<SearchKey>();
                    if (!x.sp() || !old::parse_search_key(x, *child, sp, scratch, depth + 1)) {
                        return false;
                    }
                    k.children.push_back(std::move(child));
                }
            } else if (u == "MODSEQ") {
                k.op = Op::modseq;
                sp.uses_modseq = true;
                if (!x.sp()) {
                    return false;
                }
                if (x.peek() == '"') {
                    // entry-name entry-type-req: "/flags/\\Seen" all|shared|priv
                    std::string_view name;
                    if (!x.string(name, scratch) || !x.sp() || x.atom().empty() || !x.sp()) {
                        return false;
                    }
                }
                return x.number(k.number);
            } else if (u == "NEW") {
                k.op = Op::new_;
            } else if (u == "OLD") {
                k.op = Op::old;
            } else if (u == "RECENT") {
                k.op = Op::recent;
            } else {
                return false;
            }
            return true;
        }

        inline bool judge(const SearchKey& k, SearchMessage& m, std::unique_ptr<SearchText>& text) {
            using Op = SearchKey::Op;
            auto content = [&]() -> SearchText* {
                if (!text) {
                    const std::string* s = m.content ? m.content() : nullptr;
                    if (!s) {
                        return nullptr;
                    }
                    text = std::make_unique<SearchText>();
                    text->prepare(*s);
                }
                return text.get();
            };
            switch (k.op) {
                case Op::all: return true;
                case Op::none: return false;
                case Op::and_:
                    for (const auto& c : k.children) {
                        if (!old::judge(*c, m, text)) {
                            return false;
                        }
                    }
                    return true;
                case Op::or_: return old::judge(*k.children[0], m, text) || old::judge(*k.children[1], m, text);
                case Op::not_: return !old::judge(*k.children[0], m, text);
                case Op::flags_set: return (m.flags & k.flags) == k.flags;
                case Op::flags_unset: return (m.flags & k.flags) == 0;
                case Op::keyword:
                case Op::unkeyword: {
                    bool has = false;
                    if (m.keywords) {
                        for (const auto& kw : *m.keywords) {
                            has |= iequal(kw, k.arg);
                        }
                    }
                    return k.op == Op::keyword ? has : !has;
                }
                case Op::numbers: return k.in_set(m.seq, m.largest_seq);
                case Op::uids: return k.in_set(m.uid, m.largest_uid);
                case Op::saved:
                    if (!m.saved) {
                        return false;
                    }
                    return std::binary_search(m.saved->begin(), m.saved->end(), m.uid);
                case Op::larger: return m.size > k.number;
                case Op::smaller: return m.size < k.number;
                case Op::before: return local_days(m.internal_date) < int64_t(k.number);
                case Op::on: return local_days(m.internal_date) == int64_t(k.number);
                case Op::since: return local_days(m.internal_date) >= int64_t(k.number);
                case Op::older: return m.now - m.internal_date.unix_seconds >= int64_t(k.number);
                case Op::younger: return m.now - m.internal_date.unix_seconds <= int64_t(k.number);
                case Op::modseq: return m.modseq >= k.number;
                case Op::recent: return m.recent;
                case Op::new_: return m.recent && !(m.flags & FlagSeen);
                case Op::old: return !m.recent;
                case Op::sent_before:
                case Op::sent_on:
                case Op::sent_since: {
                    SearchText* t = content();
                    if (!t) {
                        return false;
                    }
                    const Field* f = t->structure->root.field("date");
                    DateTime d;
                    if (!f || !parse_mail_date(unfold(f->value), d)) {
                        return false;
                    }
                    const int64_t days = local_days(d);
                    return k.op == Op::sent_before ? days < int64_t(k.number) : k.op == Op::sent_on ? days == int64_t(k.number) : days >= int64_t(k.number);
                }
                case Op::header: {
                    SearchText* t = content();
                    return t && match_header(*t, k);
                }
                case Op::body: {
                    SearchText* t = content();
                    return t && k.needle->in(t->body_for_search());
                }
                case Op::text: {
                    SearchText* t = content();
                    if (!t) {
                        return false;
                    }
                    for (size_t i = 0; i < t->structure->root.fields.size(); ++i) {
                        if (k.needle->in(t->value(i)) || k.needle->in(t->name(i))) {
                            return true;
                        }
                    }
                    return k.needle->in(t->body_for_search());
                }
            }
            return false;
        }

        void collect(const Part& p, int depth, std::string_view bytes, std::string& body) {
            if (depth > 40) {
                return;
            }
            if (p.multipart()) {
                for (const auto& c : p.children) {
                    old::collect(*c, depth + 1, bytes, body);
                }
                return;
            }
            if (p.embedded_message()) {
                const Part& inner = *p.children[0];
                for (const auto& f : inner.fields) {
                    body += decode_words(unfold(f.value));
                    body += '\n';
                }
                old::collect(inner, depth + 1, bytes, body);
                return;
            }
            if (p.type != "text" && !(p.type == "message")) {
                return;
            }
            std::string raw;
            decoded_content(bytes.substr(p.body_begin, p.body_end - p.body_begin), p.encoding, raw);
            const std::string* cs = p.content_type.find("charset");
            body += to_utf8(raw, cs ? std::string_view(*cs) : std::string_view());
            body += '\n';
        }

        void parse_part(std::string_view s, Part& p, size_t begin, size_t end, bool digest_child, int depth);

        void parse_multipart_body(std::string_view s, Part& p, int depth) {
            const std::string* boundary = p.content_type.find("boundary");
            if (!boundary || boundary->empty() || boundary->size() > 200) {
                return;
            }
            const std::string delim = "--" + *boundary;
            // positions of delimiter lines in [body_begin, body_end)
            size_t i = p.body_begin;
            size_t part_start = std::string_view::npos;
            const bool digest = p.subtype == "digest";
            while (i < p.body_end) {
                // i is at the start of a line
                size_t eol = s.find('\n', i);
                if (eol == std::string_view::npos || eol >= p.body_end) {
                    eol = p.body_end;
                }
                std::string_view line = s.substr(i, eol - i);
                if (line.size() >= delim.size() && line.compare(0, delim.size(), delim) == 0) {
                    std::string_view tail = line.substr(delim.size());
                    bool close = tail.size() >= 2 && tail[0] == '-' && tail[1] == '-';
                    std::string_view rest = close ? tail.substr(2) : tail;
                    bool blank = true;
                    for (char c : rest) {
                        blank &= c == ' ' || c == '\t' || c == '\r';
                    }
                    if (blank) {
                        if (part_start != std::string_view::npos) {
                            // the part ends before the CRLF in front of this line
                            size_t part_end = i;
                            if (part_end > part_start && s[part_end - 1] == '\n') {
                                --part_end;
                                if (part_end > part_start && s[part_end - 1] == '\r') {
                                    --part_end;
                                }
                            }
                            auto child = std::make_unique<Part>();
                            old::parse_part(s, *child, part_start, part_end, digest, depth + 1);
                            p.children.push_back(std::move(child));
                            if (p.children.size() > 10000) {
                                return;
                            }
                        }
                        if (close) {
                            return;
                        }
                        part_start = eol < p.body_end ? eol + 1 : p.body_end;
                    }
                }
                i = eol + 1;
            }
            if (part_start != std::string_view::npos && part_start <= p.body_end) {
                // no closing delimiter: the last part runs to the end
                auto child = std::make_unique<Part>();
                old::parse_part(s, *child, part_start, p.body_end, digest, depth + 1);
                p.children.push_back(std::move(child));
            }
        }

        void parse_part(std::string_view s, Part& p, size_t begin, size_t end, bool digest_child, int depth) {
            p.header_begin = begin;
            std::string_view region = s.substr(0, end);
            p.body_begin = std::min(header_end(region, begin), end);
            p.body_end = end;
            parse_fields(s.substr(begin, p.body_begin - begin), p.fields);
            if (const Field* ct = p.field("content-type")) {
                p.content_type = parse_params_field(ct->value);
                const size_t slash = p.content_type.value.find('/');
                std::string t = p.content_type.value.substr(0, slash);
                std::string sub = slash == std::string::npos ? std::string() : p.content_type.value.substr(slash + 1);
                if (!t.empty() && !sub.empty()) {
                    p.type = t;
                    p.subtype = sub;
                } else if (digest_child) {
                    p.type = "message";
                    p.subtype = "rfc822";
                }
            } else if (digest_child) {
                p.type = "message";
                p.subtype = "rfc822";
            }
            if (const Field* cte = p.field("content-transfer-encoding")) {
                p.encoding = to_lower(unfold(cte->value));
            }
            if (depth > 40) {
                return;
            }
            if (p.multipart()) {
                old::parse_multipart_body(s, p, depth);
            } else if (p.type == "message" && (p.subtype == "rfc822" || p.subtype == "global")) {
                auto inner = std::make_unique<Part>();
                inner->is_message = true;
                old::parse_part(s, *inner, p.body_begin, p.body_end, false, depth + 1);
                p.children.push_back(std::move(inner));
            }
        }

        inline void put_body(std::string& out, std::string_view s, const Part& p, bool extended, bool utf8, int depth);

        inline void put_body(std::string& out, std::string_view s, const Part& p, bool extended, bool utf8, int depth) {
            out += '(';
            if (p.multipart() && !p.children.empty() && depth < 40) {
                for (const auto& c : p.children) {
                    old::put_body(out, s, *c, extended, utf8, depth + 1);
                }
                out += ' ';
                put_string(out, to_upper(p.subtype), utf8);
                if (extended) {
                    out += ' ';
                    std::vector<std::pair<std::string, std::string>> params = p.content_type.list;
                    put_params(out, params, utf8);
                    put_ext_tail(out, p, utf8);
                }
                out += ')';
                return;
            }
            // a multipart without parts is shown as text/plain (RFC 9051 has no
            // form for an empty multipart)
            const bool empty_multipart = p.multipart();
            std::string type = empty_multipart ? "TEXT" : to_upper(p.type);
            std::string subtype = empty_multipart ? "PLAIN" : to_upper(p.subtype);
            put_string(out, type, utf8);
            out += ' ';
            put_string(out, subtype, utf8);
            out += ' ';
            std::vector<std::pair<std::string, std::string>> params = p.content_type.list;
            if (params.empty() && p.type == "text") {
                params.emplace_back("charset", "us-ascii");
            }
            if (empty_multipart) {
                params.clear();
            }
            put_params(out, params, utf8);
            out += ' ';
            put_field_nstring(out, p, "content-id", utf8);
            out += ' ';
            put_field_nstring(out, p, "content-description", utf8);
            out += ' ';
            if (p.encoding.empty()) {
                out += "\"7BIT\"";
            } else {
                put_string(out, to_upper(p.encoding), utf8);
            }
            out += ' ';
            const std::string_view body = s.substr(p.body_begin, p.body_end - p.body_begin);
            put_number(out, body.size());
            if (p.embedded_message() && depth < 40) {
                const Part& inner = *p.children[0];
                out += ' ';
                put_envelope(out, inner, utf8);
                out += ' ';
                old::put_body(out, s, inner, extended, utf8, depth + 1);
                out += ' ';
                put_number(out, count_lines(body));
            } else if (p.type == "text" || empty_multipart) {
                out += ' ';
                put_number(out, count_lines(body));
            }
            if (extended) {
                out += ' ';
                put_field_nstring(out, p, "content-md5", utf8);
                put_ext_tail(out, p, utf8);
            }
            out += ')';
        }

        bool parse_body(Lexer& x, body_structure& b, const string& prefix, bool top, std::string& scratch, int depth);

        bool parse_body(Lexer& x, body_structure& b, const string& prefix, bool top, std::string& scratch, int depth) {
            if (depth > 50 || !x.eat('(')) {
                return false;
            }
            if (x.peek() == '(') {
                // multipart: the parts, then the subtype
                b.type = string("multipart");
                b.part = prefix;
                size_t i = 1;
                while (x.peek() == '(') {
                    body_structure child;
                    if (!old::parse_body(x, child, str(child_part(prefix, i)), false, scratch, depth + 1)) {
                        return false;
                    }
                    b.parts.push_back(child);
                    ++i;
                    x.eat(' ');
                }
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
            if (!x.number(b.size)) {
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
                    body_structure inner;
                    const string inner_prefix = top ? string("1") : prefix;
                    if (!old::parse_body(x, inner, inner_prefix, false, scratch, depth + 1)) {
                        return false;
                    }
                    if (!inner.is_multipart()) {
                        inner.part = str(child_part(inner_prefix, 1));
                    }
                    b.parts.push_back(inner);
                    if (!x.sp() || !x.number(b.lines)) {
                        return false;
                    }
                } else {
                    x.seek(at);
                }
            } else if (b.type == "text") {
                if (!x.sp() || !x.number(b.lines)) {
                    return false;
                }
            }
            if (x.eat(' ')) {
                // body-ext-1part: md5, then the rest
                if (!parse_nstring_into(x, b.md5, scratch) || !parse_body_ext_tail(x, b, scratch)) {
                    return false;
                }
            }
            return x.eat(')');
        }

        bool parse_thread_list(Lexer& x, thread& node, size_t depth, int nesting, bool* too_deep) {
            if (nesting > 200) {
                if (too_deep) {
                    *too_deep = true;
                }
                return false;
            }
            if (!x.eat('(')) {
                return false;
            }
            // the chain as a list of numbers, then the nested threads
            std::vector<uint32_t> members;
            while (x.peek() >= '0' && x.peek() <= '9') {
                uint32_t n;
                if (!x.nz_number(n)) {
                    return false;
                }
                members.push_back(n);
                x.eat(' ');
            }
            if (depth + members.size() > MaxThreadDepth) {
                if (too_deep) {
                    *too_deep = true;
                }
                return false;   // checked once a chain (its numbers are bounded by the line's 1 MiB)
            }
            // the nested lists hang under the chain's last member (or under a
            // node of their own, uid 0, when there is no chain)
            const size_t below = depth + std::max<size_t>(members.size(), 1);
            vector<thread> nested;
            while (x.peek() == '(') {
                thread t;
                if (!old::parse_thread_list(x, t, below, nesting + 1, too_deep)) {
                    return false;
                }
                nested.push_back(std::move(t));
                x.eat(' ');
            }
            if (!x.eat(')') || (members.empty() && nested.empty())) {
                return false;
            }
            // built from the end of the chain, each node moved into its
            // parent (a copy of the chain so far at each step was O(n²))
            if (members.empty()) {
                node.uid = 0;
                node.children = std::move(nested);
                return true;
            }
            thread tail;
            tail.uid = members.back();
            tail.children = std::move(nested);
            for (size_t i = members.size() - 1; i-- > 0;) {
                thread parent;
                parent.uid = members[i];
                parent.children.push_back(std::move(tail));
                tail = std::move(parent);
            }
            node = std::move(tail);
            return true;
        }
}

namespace {
    using namespace sgcl;
    namespace imap = sgcl::net::imap;
    namespace d = sgcl::net::imap::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }


    bool same_key(const d::SearchKey& a, const d::SearchKey& b) {
        if (a.op != b.op || a.flags != b.flags || a.arg != b.arg || a.value != b.value || a.number != b.number || a.set.fixed != b.set.fixed
            || a.set.star != b.set.star || a.set.star_low != b.set.star_low || a.set.star_high != b.set.star_high || a.children.size() != b.children.size()
            || bool(a.needle) != bool(b.needle)) {
            return false;
        }
        for (size_t i = 0; i < a.children.size(); ++i) {
            if (!same_key(*a.children[i], *b.children[i])) {
                return false;
            }
        }
        return true;
    }

    bool same_part(const d::Part& a, const d::Part& b) {
        if (a.header_begin != b.header_begin || a.body_begin != b.body_begin || a.body_end != b.body_end || a.type != b.type || a.subtype != b.subtype
            || a.encoding != b.encoding || a.is_message != b.is_message || a.fields.size() != b.fields.size() || a.content_type.value != b.content_type.value
            || a.content_type.list != b.content_type.list || a.children.size() != b.children.size()) {
            return false;
        }
        for (size_t i = 0; i < a.fields.size(); ++i) {
            if (a.fields[i].name != b.fields[i].name || a.fields[i].value != b.fields[i].value) {
                return false;
            }
        }
        for (size_t i = 0; i < a.children.size(); ++i) {
            if (!same_part(*a.children[i], *b.children[i])) {
                return false;
            }
        }
        return true;
    }

    void show(std::string& out, const imap::body_structure& b) {
        auto put = [&](const sgcl::string& v) {
            out += std::to_string(v.size()) + ':' + std::string(v.as_string_view());
        };
        out += '(';
        for (const auto* v : {&b.type, &b.subtype, &b.id, &b.description, &b.encoding, &b.md5, &b.disposition, &b.location, &b.part}) {
            put(*v);
        }
        for (const auto& [k, v] : b.parameters) {
            put(k);
            put(v);
        }
        out += '|';
        for (const auto& [k, v] : b.disposition_parameters) {
            put(k);
            put(v);
        }
        out += '|';
        for (const auto& l : b.language) {
            put(l);
        }
        out += std::to_string(b.size) + ',' + std::to_string(b.lines) + (b.envelope ? "e" : "-");
        if (b.envelope) {
            put(b.envelope->subject);
            put(b.envelope->message_id);
        }
        for (const auto& c : b.parts) {
            show(out, c);
        }
        out += ')';
    }

    void show(std::string& out, const imap::thread& t) {
        out += '(' + std::to_string(t.uid);
        for (const auto& c : t.children) {
            show(out, c);
        }
        out += ')';
    }

    // The keys' bytes as a server's BODYSTRUCTURE and THREAD: the loops and
    // the calls a level read the same
    void responses(std::string_view text) {
        std::string scratch;
        {
            d::Lexer x(text), y(text);
            imap::body_structure a, b;
            const bool ok = d::parse_body(x, a, string(), true, scratch, 0);
            const bool old_ok = d::old::parse_body(y, b, string(), true, scratch, 0);
            check(ok == old_ok);
            if (ok) {
                std::string sa, sb;
                show(sa, a);
                show(sb, b);
                check(sa == sb && x.position() == y.position());
            }
        }
        d::Lexer x(text), y(text);
        vector<imap::thread> a, b;
        bool deep_a = false, deep_b = false;
        const bool ok = d::parse_threads(x, a, &deep_a);
        bool old_ok = true;
        while (y.peek() == '(') {
            imap::thread t;
            if (!d::old::parse_thread_list(y, t, 0, 0, &deep_b)) {
                old_ok = false;
                break;
            }
            b.push_back(std::move(t));
            y.eat(' ');
        }
        old_ok = old_ok && y.at_end();
        check(ok == old_ok && deep_a == deep_b && a.size() == b.size());
        if (ok) {
            std::string sa, sb;
            for (const auto& t : a) {
                show(sa, t);
            }
            for (const auto& t : b) {
                show(sb, t);
            }
            check(sa == sb);
        }
    }

    void structure(const std::string& msg) {
        d::Structure st(msg);
        d::Part old_root;
        old_root.is_message = true;
        d::old::parse_part(msg, old_root, 0, msg.size(), false, 0);
        check(same_part(st.root, old_root));
        for (bool ext : {false, true}) {
            std::string a, b;
            d::put_body(a, msg, st.root, ext, ext);
            d::old::put_body(b, msg, st.root, ext, ext, 0);
            check(a == b);
        }
        d::SearchText t;
        t.prepare(msg);
        std::string old_body;
        d::old::collect(st.root, 0, msg, old_body);
        check(t.body_text() == old_body);
        for (bool ext : {false, true}) {
            std::string bs;
            d::put_body(bs, msg, st.root, ext, ext);
            std::string line = "* 1 FETCH (" + std::string(ext ? "BODYSTRUCTURE " : "BODY ") + bs + ")";
            d::Response r;
            check(d::parse_response(line, r));
            d::Lexer x(std::string_view(line).substr(r.data_at));
            imap::message m;
            std::string scratch;
            check(d::parse_fetch(x, m, scratch));
            check(m.body_structure.has_value());
        }
        std::string env;
        d::put_envelope(env, st.root, true);
        std::string line = "* 1 FETCH (ENVELOPE " + env + ")";
        d::Response r;
        check(d::parse_response(line, r));
        d::Lexer x(std::string_view(line).substr(r.data_at));
        imap::message m;
        std::string scratch;
        check(d::parse_fetch(x, m, scratch));
        for (const char* spec : {"", "1", "2", "1.1", "2.1.2", "HEADER", "TEXT", "1.MIME", "2.HEADER", "1.2.TEXT", "HEADER.FIELDS (SUBJECT FROM)",
                                 "HEADER.FIELDS.NOT (SUBJECT)", "3.1.HEADER.FIELDS (TO)"}) {
            d::Section sec;
            if (!d::parse_section(spec, sec)) {
                continue;
            }
            std::string out;
            if (d::section_bytes(msg, st.root, sec, out)) {
                check(out.size() <= msg.size() + 2);
            }
            const d::Part* p = d::resolve_part(st.root, sec.path);
            if (p) {
                check(p->header_begin <= p->body_begin && p->body_begin <= p->body_end && p->body_end <= msg.size());
                std::string decoded;
                d::decoded_content(std::string_view(msg).substr(p->body_begin, p->body_end - p->body_begin), p->encoding, decoded);
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view in(reinterpret_cast<const char*>(data), size);
    const size_t nul = in.find('\0');
    const std::string_view keys = nul == std::string_view::npos ? in : in.substr(0, nul);
    const std::string msg(nul == std::string_view::npos ? std::string_view() : in.substr(nul + 1));
    structure(msg);
    d::SearchKey root;
    d::SearchParse sp;
    d::Lexer x(keys);
    std::string scratch;
    const bool ok = d::parse_search_keys(x, root, sp, scratch, 0) && x.at_end();
    d::SearchKey old_root;
    d::SearchParse old_sp;
    d::Lexer old_x(keys);
    const bool old_ok = d::old::parse_search_keys(old_x, old_root, old_sp, scratch, 0) && old_x.at_end();
    check(ok == old_ok && (!ok || (same_key(root, old_root) && sp.needs_content == old_sp.needs_content && sp.uses_modseq == old_sp.uses_modseq
                                   && sp.uses_saved == old_sp.uses_saved)));
    responses(keys);
    std::vector<uint32_t> saved = {2};
    std::vector<std::string> keywords = {"$Work"};
    for (uint32_t i = 1; i <= 3 && ok; ++i) {
        d::SearchMessage m;
        m.seq = i;
        m.uid = i * 10;
        m.flags = uint8_t(i * 5);
        m.keywords = i == 2 ? &keywords : nullptr;
        m.size = msg.size() * i;
        m.internal_date = d::DateTime{int64_t(1700000000) + int64_t(i) * 86400, int(i) * 60 - 120};
        m.modseq = i * 7;
        m.largest_seq = 3;
        m.largest_uid = 30;
        m.now = 1800000000;
        m.saved = &saved;
        m.content = [&msg]() -> const std::string* { return &msg; };
        std::unique_ptr<d::SearchText> text, old_text;
        check(d::judge(root, m, text) == d::old::judge(root, m, old_text));
    }
    // SORT's information and THREAD's algorithms over copies
    std::vector<d::SortInfo> infos;
    for (int i = 0; i < 3; ++i) {
        infos.push_back(d::sort_info(msg, d::DateTime{int64_t(i), 0}));
    }
    std::vector<d::SortItem> items;
    for (uint32_t i = 0; i < 3; ++i) {
        items.push_back(d::SortItem{i + 1, i + 1, i, d::DateTime{}, &infos[i]});
    }
    std::vector<d::SortKey> keys_all = {{d::SortKey::Kind::subject, false}, {d::SortKey::Kind::date, true}, {d::SortKey::Kind::display_from, false}};
    d::sort_items(items, keys_all);
    for (int alg = 0; alg < 2; ++alg) {
        auto roots = alg ? d::thread_references(items) : d::thread_ordered_subject(items);
        std::string out;
        for (const auto& r : roots) {
            d::put_thread(out, *r, items, true);
        }
        for (char c : std::string("123")) {
            check(std::count(out.begin(), out.end(), c) == 1);
        }
    }
    (void)d::base_subject(keys);
    return 0;
}
