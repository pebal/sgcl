//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/email.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/mail_text.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <src/core/detail/text_simd.h>
#include <sgcl/txt/idna.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        vector<byte> mail_bytes(std::string_view s) {
            vector<byte> v;
            VectorOverwrite::resize(v, s.size());
            if (!s.empty()) {
                copy_bytes(v.data(), s.data(), s.size());
            }
            return v;
        }

        const MailField* mail_find(const MailPart& p, std::string_view name) noexcept {
            for (auto& f : p.fields) {
                if (mail_iequal(f.name.as_string_view(), name)) {
                    return &f;
                }
            }
            return nullptr;
        }

        std::string mail_field_text(const MailField& f) {
            if (!f.raw) {
                return std::string(f.value.as_string_view());
            }
            std::string u = mail_unfold(f.value.as_string_view());
            return mail_decode_words(mail_trim(u));
        }

        // A field's value as header() gives it: a program's value and a
        // plain wire value without an encoded word (MailField::plain, the
        // text kept without the space after the colon) are the field's own
        // string, the same object; another wire value with no line break and
        // no encoded word is its text trimmed, one copy (what
        // mail_field_text's unfolding and decoding give it); any other value
        // goes through mail_field_text
        static string mail_field_string(const MailField& f) {
            if (!f.raw) {
                return f.value;
            }
            const std::string_view v = f.value.as_string_view();
            if (f.plain && v.find("=?") == std::string_view::npos) {
                return f.value;   // the text itself: one line, its ends trimmed at the parse
            }
            if (v.find_first_of("\r\n") == std::string_view::npos && v.find("=?") == std::string_view::npos) {
                return string(mail_trim(v));
            }
            return string(mail_field_text(f));
        }

        std::string mail_field_structured(const MailField& f) {
            if (!f.raw) {
                return std::string(f.value.as_string_view());
            }
            return std::string(mail_trim(mail_unfold(f.value.as_string_view())));
        }

        void mail_set(MailPart& p, const string& name, const string& value, bool raw) {
            bool found = false;
            size_t kept = 0;
            for (size_t i = 0; i < p.fields.size(); ++i) {
                if (mail_iequal(p.fields[i].name.as_string_view(), name.as_string_view())) {
                    if (found) {
                        continue;
                    }
                    found = true;
                    p.fields[i].value = value;
                    p.fields[i].raw = raw;
                    p.fields[i].wire = false;
                    p.fields[i].plain = false;
                }
                if (kept != i) {
                    p.fields[kept] = p.fields[i];
                }
                ++kept;
            }
            if (found) {
                p.fields.resize(kept);
            } else {
                p.fields.push_back(MailField{name, value, raw});
            }
        }

        void mail_remove(MailPart& p, std::string_view name) {
            size_t kept = 0;
            for (size_t i = 0; i < p.fields.size(); ++i) {
                if (mail_iequal(p.fields[i].name.as_string_view(), name)) {
                    continue;
                }
                if (kept != i) {
                    p.fields[kept] = p.fields[i];
                }
                ++kept;
            }
            p.fields.resize(kept);
        }

        auto MailType::param(std::string_view name) const noexcept -> const std::string* {
            for (auto& p : params) {
                if (p.name == name) {
                    return &p.value;
                }
            }
            return nullptr;
        }

        MailType mail_type(const MailPart& p) {
            MailType t;
            if (auto f = mail_find(p, "content-type")) {
                t.type = mail_parse_params(mail_field_structured(*f), t.params);
                if (t.type.find('/') == std::string::npos || t.type.front() == '/' || t.type.back() == '/') {
                    // RFC 2045 §5.2: a type that cannot be read is text/plain (its charset kept)
                    t.type = "text/plain";
                }
            } else {
                t.type = p.default_rfc822 ? "message/rfc822" : "text/plain";
            }
            return t;
        }

        std::string mail_disposition(const MailPart& p, std::vector<MailParam>* params) {
            if (auto f = mail_find(p, "content-disposition")) {
                std::vector<MailParam> local;
                return mail_parse_params(mail_field_structured(*f), params ? *params : local);
            }
            return std::string();
        }

        std::string mail_filename(const MailPart& p) {
            std::vector<MailParam> params;
            mail_disposition(p, &params);
            for (auto& q : params) {
                if (q.name == "filename") {
                    return q.value;
                }
            }
            auto t = mail_type(p);
            if (auto n = t.param("name")) {
                return *n;
            }
            return std::string();
        }

        bool mail_is_attachment(const MailPart& p) {
            if (!p.parts.empty()) {
                return false;
            }
            std::string d = mail_disposition(p);
            if (d == "attachment") {
                return true;
            }
            if (d == "inline") {
                return false;
            }
            return !mail_filename(p).empty();
        }

        string mail_text_of(const MailPart& p) {
            auto t = mail_type(p);
            const std::string* cs = t.param("charset");
            const std::string_view content = mail_content_view(p);
            optional<string> converted = mail_charset_converted(content, cs ? std::string_view(*cs) : std::string_view());
            const std::string_view text = converted ? converted->as_string_view() : content;
            const char* cr = static_cast<const char*>(text.empty() ? nullptr : std::memchr(text.data(), '\r', text.size()));
            if (!cr) {
                return converted ? std::move(*converted) : string(text);
            }
            // CRLF and a CR alone each LF: written once into the string,
            // at most as long as the text (the bytes before the first CR
            // copied whole)
            return StringAccess::bounded<string>(text.size(), [&](char* o) {
                const size_t head = size_t(cr - text.data());
                copy_bytes(o, text.data(), head);
                size_t n = head;
                for (size_t i = head; i < text.size(); ++i) {
                    const char c = text[i];
                    if (c == '\r') {
                        o[n++] = '\n';
                        i += i + 1 < text.size() && text[i + 1] == '\n';
                    } else {
                        o[n++] = c;
                    }
                }
                return n;
            });
        }

        vector<byte> mail_crlf(std::string_view text) {
            std::string out;
            out.reserve(text.size() + text.size() / 32 + 2);
            // the lines at once, each line ending (CR, LF or CRLF) as CRLF
            namespace text_simd = sgcl::detail::text_simd;
            const char* p = text.data();
            const char* end = p + text.size();
            for (;;) {
                const char* q = text_simd::find_first_of(p, end, text_simd::small_set('\r', '\n'));
                out.append(p, size_t(q - p));
                if (q == end) {
                    break;
                }
                out += "\r\n";
                p = q + 1;
                if (*q == '\r' && p != end && *p == '\n') {
                    ++p;
                }
            }
            return mail_bytes(out);
        }

        tracked_ptr<MailPart> mail_leaf(std::string_view content_type, vector<byte> content) {
            tracked_ptr p = make_tracked<MailPart>();
            p->fields.push_back(MailField{string("Content-Type"), mail_raw(content_type), true});
            p->content = std::move(content);
            return p;
        }

        tracked_ptr<MailPart> mail_text_leaf(std::string_view subtype, std::string_view text) {
            std::string t = "text/";
            t += subtype;
            t += "; charset=utf-8";
            return mail_leaf(t, mail_crlf(text));
        }

        string mail_disposition_value(std::string_view type, std::string_view filename) {
            if (!mail_token(type)) {
                throw invalid_argument("sgcl::encoding::email: a Content-Disposition type that is no token");
            }
            std::string v(type);
            if (!filename.empty()) {
                mail_write_param(v, "filename", filename);
            }
            return mail_raw(v);
        }

        std::string mail_domain_of(const MailPart& root) {
            if (auto f = mail_find(root, "from")) {
                std::vector<MailMailbox> list;
                if (mail_address_list(mail_field_structured(*f), list, nullptr) && !list.empty()) {
                    auto at = list.front().addr.rfind('@');
                    if (at != std::string::npos) {
                        std::string d = list.front().addr.substr(at + 1);
                        if (!d.empty() && d.front() != '[' && mail_ascii(d)) {
                            return d;
                        }
                        if (!d.empty() && d.front() != '[') {
                            if (auto a = txt::idna::to_ascii(string(d))) {
                                return std::string(a->as_string_view());
                            }
                        }
                    }
                }
            }
            return "localhost";
        }

        string mail_new_id(const MailPart& root) {
            std::string id = "<";
            mail_random(id, 24);
            id += '@';
            id += mail_domain_of(root);
            id += '>';
            return string(id);
        }

        tracked_ptr<MailPart> mail_content_copy(const MailPart& p) {
            tracked_ptr c = make_tracked<MailPart>();
            for (auto& f : p.fields) {
                if (f.name.size() >= 8 && mail_iequal(f.name.as_string_view().substr(0, 8), "content-")) {
                    c->fields.push_back(f);
                }
            }
            c->content = p.content;
            c->message_text = p.message_text;
            c->parts = p.parts;
            c->message = p.message;
            c->default_rfc822 = p.default_rfc822;
            return c;
        }

        bool mail_contains(const tracked_ptr<MailPart>& p, const MailPart* target) {
            if (p.get() == target) {
                return true;
            }
            if (!target->linked || (p->parts.empty() && !p->message)) {
                return false;   // a part nothing holds is inside no other: a tree built from its leaves up costs no walk
            }
            sgcl::detail::SmallVector<const MailPart*, 16> todo;
            std::unordered_set<const MailPart*> seen;
            todo.push_back(p.get());
            seen.insert(p.get());
            while (!todo.empty()) {
                const MailPart* at = todo[todo.size() - 1];
                todo.resize(todo.size() - 1);
                auto visit = [&](const tracked_ptr<MailPart>& c) {
                    if (c.get() == target) {
                        return true;
                    }
                    if ((!c->parts.empty() || c->message) && seen.insert(c.get()).second) {
                        todo.push_back(c.get());
                    }
                    return false;
                };
                for (const auto& c : at->parts) {
                    if (visit(c)) {
                        return true;
                    }
                }
                if (at->message && visit(at->message)) {
                    return true;
                }
            }
            return false;
        }

        void mail_decompose(const tracked_ptr<MailPart>& root, MailPieces& out) {
            mail_leaves(root, [&](const tracked_ptr<MailPart>& node, const MailPart* parent) {
                auto t = mail_type(*node);
                const bool top = parent == nullptr;
                if (top && node->content.empty() && t.type == "text/plain" && !mail_find(*node, "content-disposition")) {
                    return true;   // the empty text of a message just made: no text yet
                }
                tracked_ptr<MailPart> leaf = top ? mail_content_copy(*node) : node;
                if (node->message || t.type == "message/rfc822") {
                    out.attachments.push_back(leaf);
                    return true;
                }
                const std::string d = mail_disposition(*node);
                const bool plain = d != "attachment" && mail_filename(*node).empty();
                if (t.type == "text/plain" && plain && !out.text) {
                    out.text = leaf;
                } else if (t.type == "text/html" && plain && !out.html) {
                    out.html = leaf;
                } else if (mail_find(*node, "content-id") && (d == "inline" || (parent && mail_type(*parent).type == "multipart/related"))) {
                    out.related.push_back(leaf);
                } else if (t.type.starts_with("multipart/")) {
                    return true;   // an empty multipart: nothing
                } else {
                    out.attachments.push_back(leaf);
                }
                return true;
            });
        }

        tracked_ptr<MailPart> mail_multipart(std::string_view subtype, std::string_view extra) {
            tracked_ptr p = make_tracked<MailPart>();
            std::string t = "multipart/";
            t += subtype;
            t += extra;
            p->fields.push_back(MailField{string("Content-Type"), mail_raw(t), true});
            return p;
        }

        void mail_recompose(MailPart& root, MailPieces& pc) {
            tracked_ptr<MailPart> html = pc.html;
            if (html && !pc.related.empty()) {
                tracked_ptr rel = mail_multipart("related", "; type=\"text/html\"");
                mail_link(rel->parts, html);
                for (auto& r : pc.related) {
                    mail_link(rel->parts, r);
                }
                html = rel;
            } else if (!pc.related.empty()) {
                for (auto& r : pc.related) {
                    pc.attachments.push_back(r);
                }
            }
            tracked_ptr<MailPart> body;
            if (pc.text && html) {
                body = mail_multipart("alternative");
                mail_link(body->parts, pc.text);
                mail_link(body->parts, html);
            } else if (pc.text) {
                body = pc.text;
            } else if (html) {
                body = html;
            }
            tracked_ptr<MailPart> top = body;
            if (!pc.attachments.empty()) {
                top = mail_multipart("mixed");
                if (body) {
                    mail_link(top->parts, body);
                }
                for (auto& a : pc.attachments) {
                    mail_link(top->parts, a);
                }
            }
            if (!top) {
                top = mail_text_leaf("plain", "");
            }
            size_t kept = 0;
            for (size_t i = 0; i < root.fields.size(); ++i) {
                auto& f = root.fields[i];
                if (f.name.size() >= 8 && mail_iequal(f.name.as_string_view().substr(0, 8), "content-")) {
                    continue;
                }
                if (kept != i) {
                    root.fields[kept] = root.fields[i];
                }
                ++kept;
            }
            root.fields.resize(kept);
            for (auto& f : top->fields) {
                if (f.name.size() >= 8 && mail_iequal(f.name.as_string_view().substr(0, 8), "content-")) {
                    root.fields.push_back(f);
                }
            }
            root.content = top->content;
            root.message_text = top->message_text;
            root.parts = top->parts;
            root.message = top->message;
            root.default_rfc822 = false;
        }

        const MailPart* mail_find_body(const tracked_ptr<MailPart>& root, std::string_view type) {
            const MailPart* found = nullptr;
            mail_leaves(root, [&](const tracked_ptr<MailPart>& p, const MailPart*) {
                if (!p->message && mail_type(*p).type == type && mail_disposition(*p) != "attachment" && mail_filename(*p).empty()) {
                    found = p.get();
                    return false;
                }
                return true;
            });
            return found;
        }

        void mail_collect_attachments(const tracked_ptr<MailPart>& root, vector<tracked_ptr<MailPart>>& out) {
            mail_leaves(root, [&](const tracked_ptr<MailPart>& p, const MailPart* parent) {
                if (parent && (p->message || mail_is_attachment(*p))) {
                    out.push_back(p);
                }
                return true;
            });
        }

        bool mail_address_field(std::string_view name) noexcept {
            static constexpr std::string_view Names[] = {"from", "sender", "reply-to", "to", "cc", "bcc", "resent-from", "resent-sender",
                                                          "resent-to", "resent-cc", "resent-bcc", "disposition-notification-to",
                                                          "return-receipt-to", "mail-followup-to", "mail-reply-to"};
            for (auto n : Names) {
                if (mail_iequal(name, n)) {
                    return true;
                }
            }
            return false;
        }

        bool mail_verbatim_field(std::string_view name) noexcept {
            static constexpr std::string_view Names[] = {"message-id", "in-reply-to", "references", "content-id", "date", "mime-version",
                                                          "content-type", "content-disposition", "content-transfer-encoding",
                                                          "resent-message-id", "resent-date", "received", "return-path", "list-id",
                                                          "dkim-signature", "arc-seal", "arc-message-signature", "authentication-results"};
            for (auto n : Names) {
                if (mail_iequal(name, n)) {
                    return true;
                }
            }
            return false;
        }
    }

    email::email(const fields& f)
    : email() {
        if (!f.from.empty()) {
            set_from(f.from);
        }
        for (auto& list : f.to) {
            if (!list.empty()) {
                add_to(list);
            }
        }
        for (auto& list : f.cc) {
            if (!list.empty()) {
                add_cc(list);
            }
        }
        for (auto& list : f.bcc) {
            if (!list.empty()) {
                add_bcc(list);
            }
        }
        if (!f.subject.empty()) {
            set_subject(f.subject);
        }
        if (!f.text.empty()) {
            set_text(f.text);
        }
        if (!f.html.empty()) {
            set_html(f.html);
        }
    }

    email::email(string_view from, const vector<string>& to, const string& subject, string_view text)
    : email() {
        set_from(from);
        for (auto& list : to) {
            add_to(list);
        }
        set_subject(subject);
        set_text(text);
    }

    auto email::header(string_view name) const -> string {
        if (auto f = detail::mail_find(*_root, name)) {
            return detail::mail_field_string(*f);
        }
        return string();
    }

    auto email::header_all(string_view name) const -> vector<string> {
        vector<string> out;
        for (auto& f : _root->fields) {
            if (detail::mail_iequal(f.name.as_string_view(), name)) {
                out.push_back(detail::mail_field_string(f));
            }
        }
        return out;
    }

    auto email::headers() const -> vector<pair<string, string>> {
        vector<pair<string, string>> out;
        for (auto& f : _root->fields) {
            out.push_back(pair<string, string>(f.name, detail::mail_field_string(f)));
        }
        return out;
    }

    email& email::set_header(const string& name, const string& value) {
        detail::mail_check_name(name);
        detail::mail_set(*_root, name, value, false);
        if (detail::mail_iequal(name.as_string_view(), "message-id")) {
            _root->generated_id = false;
        }
        return *this;
    }

    auto email::date() const -> optional<time::datetime> {
        if (auto f = detail::mail_find(*_root, "date")) {
            if (auto t = time::datetime::parse(string(detail::mail_field_structured(*f)), time::email)) {
                return *t;
            }
        }
        return nullopt;
    }

    auto email::message_id() const -> string {
        if (auto f = detail::mail_find(*_root, "message-id")) {
            return string(detail::mail_field_structured(*f));
        }
        return string();
    }

    email& email::set_message_id(string_view id) {
        std::string v(detail::mail_trim(id));
        if (v.empty() || v.front() != '<') {
            v = "<" + v + ">";
        }
        detail::mail_set(*_root, string("Message-ID"), string(v), false);
        _root->generated_id = false;
        return *this;
    }

    auto email::text() const -> string {
        if (auto p = detail::mail_find_body(_root, "text/plain")) {
            return detail::mail_text_of(*p);
        }
        return string();
    }

    auto email::html() const -> string {
        if (auto p = detail::mail_find_body(_root, "text/html")) {
            return detail::mail_text_of(*p);
        }
        return string();
    }

    auto email::attach(string_view path) -> expected<void, io::error> {
        auto data = io::read_file(path);
        if (!data) {
            return io::detail::fail(data);
        }
        attach(io::path::detail::base_view(path), *data);   // base's piece where it lies: no string of the path
        return {};
    }

    email& email::attach(string_view filename, span<const byte> data, string_view content_type) {
        auto leaf = _leaf_of(filename, data, content_type);
        leaf->fields.push_back(detail::MailField{string("Content-Disposition"), detail::mail_disposition_value("attachment", filename), true});
        detail::mail_restructure(_root, [&](detail::MailPieces& pc) { pc.attachments.push_back(leaf); });
        return *this;
    }

    auto email::embed(string_view path) -> expected<string, io::error> {
        auto data = io::read_file(path);
        if (!data) {
            return io::detail::fail(data);
        }
        return embed(io::path::detail::base_view(path), *data);
    }

    auto email::embed(string_view filename, span<const byte> data, string_view content_type) -> string {
        auto leaf = _leaf_of(filename, data, content_type);
        std::string id;
        detail::mail_random(id, 16);
        id += '@';
        id += detail::mail_domain_of(*_root);
        leaf->fields.push_back(detail::MailField{string("Content-Disposition"), detail::mail_disposition_value("inline", filename), true});
        leaf->fields.push_back(detail::MailField{string("Content-ID"), detail::mail_raw("<" + id + ">"), true});
        detail::mail_restructure(_root, [&](detail::MailPieces& pc) { pc.related.push_back(leaf); });
        return string(id);
    }

    auto email::write_to(const io::writer& w, const write_options& o) const -> expected<void, io::error> {
        auto r = w.write(to_string(o));
        if (!r) {
            return io::detail::fail(r);
        }
        return {};
    }

    auto email::save(string_view path, const write_options& o) const -> expected<void, error> {
        if (auto w = io::write_file(path, to_string(o)); !w) {
            return unexpected(detail::file_error(w.error()));
        }
        return {};
    }

    void email::_init() noexcept {
        _root->fields.push_back(detail::MailField{string("Date"), time::now().format(time::email), false});
        _root->fields.push_back(detail::MailField{string("Message-ID"), detail::mail_new_id(*_root), false});
        _root->generated_id = true;
        _root->fields.push_back(detail::MailField{string("Content-Type"), detail::mail_raw("text/plain; charset=utf-8"), true});
    }

    auto email::_leaf_of(string_view filename, span<const byte> data, string_view content_type) -> tracked_ptr<detail::MailPart> {
        if (detail::mail_has_ctl(content_type)) {
            // written as it is into the part's head: a CR or LF in it would
            // write a field of its own ("text/plain\r\nBcc: ...")
            throw invalid_argument("sgcl::encoding::email: a content type with a control character");
        }
        std::string type(content_type);
        if (type.empty()) {
            const string by_name = mime::type_by_extension(filename);
            type = by_name.empty() ? "application/octet-stream" : std::string(by_name.as_string_view());
        }
        return detail::mail_leaf(type, detail::mail_bytes(std::string_view(reinterpret_cast<const char*>(data.data()), data.size())));
    }
}

namespace sgcl::inline v1::encoding::detail {
    void MailWriter::field(const MailField& f) {
        const std::string_view name = f.name.as_string_view();
        if (f.raw && f.wire) {
            out.append(name);
            out += f.plain ? ": " : ":";
            out.append(f.value.as_string_view());
            out += "\r\n";
            return;
        }
        if (f.raw) {
            // a value the library made of a program's (a Content-Type, a
            // disposition and its parameters, a Content-ID): folded, a
            // word past a line of 998 refused, as in any structured field
            // (written on one line, a type or a name of 1100 characters
            // was a line of 1114)
            mail_fold_field(out, name, f.value.as_string_view(), true);
            return;
        }
        std::string_view v = f.value.as_string_view();
        if (mail_address_field(name)) {
            std::vector<MailMailbox> list;
            if (mail_address_list(v, list, nullptr) && !list.empty()) {
                std::string value;
                for (size_t i = 0; i < list.size(); ++i) {
                    if (i) {
                        value += ", ";
                    }
                    mail_write_mailbox(list[i].name, list[i].addr, o.allow_utf8, value);
                }
                mail_fold_field(out, name, value);
                return;
            }
        }
        if (mail_verbatim_field(name)) {
            std::string clean;
            for (char c : v) {
                clean += mail_ctl(c) ? ' ' : c;   // no control in the head: CR and LF, NUL and ESC alike
            }
            mail_fold_field(out, name, clean, false);
            return;
        }
        mail_fold_field(out, name, mail_encode_unstructured(v, o.allow_utf8, mail_word_room(name)), false);
    }

    auto MailWriter::choose(const MailPart& p, const MailType& t) -> MailCte {
        std::string orig;
        if (auto f = mail_find(p, "content-transfer-encoding")) {
            orig = mail_lowered(mail_field_structured(*f));
        }
        if (orig == "base64") {
            return MailCte::base64;
        }
        if (orig == "quoted-printable") {
            return MailCte::qp;
        }
        const bool text = t.type.starts_with("text/") || (t.type.starts_with("message/") && !p.message);
        const std::string_view bytes = mail_content_view(p);
        if (!text && orig.empty() && !bytes.empty() && !mail_find(p, "content-transfer-encoding")) {
            // a program's binary part: scanned only for the 7bit of a small ASCII file
            if (bytes.size() > 4096) {
                return MailCte::base64;
            }
        }
        size_t high = 0, controls = 0, bare = 0, line = 0, longest = 0, escapes = 0;
        const auto* d = reinterpret_cast<const uint8_t*>(bytes.data());
        const size_t n = bytes.size();
        for (size_t i = 0; i < n; ++i) {
            uint8_t c = d[i];
            if (c == '\r') {
                if (i + 1 < n && d[i + 1] == '\n') {
                    ++i;
                } else {
                    ++bare;
                }
                longest = std::max(longest, line);
                line = 0;
                continue;
            }
            if (c == '\n') {
                ++bare;
                longest = std::max(longest, line);
                line = 0;
                continue;
            }
            ++line;
            if (c >= 0x80) {
                ++high;
                ++escapes;
            } else if ((c < 0x20 && c != '\t') || c == 0x7F) {
                ++controls;
                ++escapes;
            } else if (c == '=') {
                ++escapes;
            }
        }
        longest = std::max(longest, line);
        const bool lines_ok = longest <= 998 && controls == 0 && (text || bare == 0);
        if (high == 0 && lines_ok) {
            return MailCte::seven;
        }
        if (o.allow_8bit && lines_ok) {
            return MailCte::eight;
        }
        if (!text) {
            return MailCte::base64;
        }
        return escapes * 6 <= n ? MailCte::qp : MailCte::base64;
    }

    void MailWriter::lines(std::string_view s) {
        // a CRLF stays in the run; a CR or an LF alone becomes one
        namespace text_simd = sgcl::detail::text_simd;
        const char* p = s.data();
        const char* end = p + s.size();
        const char* from = p;
        for (;;) {
            const char* q = text_simd::find_first_of(p, end, text_simd::small_set('\r', '\n'));
            if (q == end) {
                break;
            }
            if (*q == '\r' && q + 1 != end && q[1] == '\n') {
                p = q + 2;
                continue;
            }
            out.append(from, size_t(q - from));
            out += "\r\n";
            from = p = q + 1;
        }
        out.append(from, size_t(end - from));
    }

    void MailWriter::base64_lines(std::string_view s) {
        const size_t whole = s.size() / 57;
        const size_t rest = s.size() % 57;
        const size_t chars = whole * 78 + (rest ? (rest + 2) / 3 * 4 + 2 : 0);
        size_t at = out.size();
        out.resize(at + chars);
        char* o = out.data() + at;
        const char* p = s.data();
        for (size_t k = 0; k < whole; ++k) {
            base64::standard.encode_to(span<char>(o, 76), span<const byte>(reinterpret_cast<const byte*>(p), 57));
            o[76] = '\r';
            o[77] = '\n';
            o += 78;
            p += 57;
        }
        if (rest) {
            size_t m = base64::standard.encode_to(span<char>(o, (rest + 2) / 3 * 4), span<const byte>(reinterpret_cast<const byte*>(p), rest));
            o[m] = '\r';
            o[m + 1] = '\n';
        }
    }

    void MailWriter::head(const MailPart& p, bool top, bool skip_type, const char* cte) {
        bool cte_written = false;
        bool mime_version = !top || mail_find(p, "mime-version");
        for (auto& f : p.fields) {
            const std::string_view n = f.name.as_string_view();
            if (!mime_version && n.size() >= 8 && mail_iequal(n.substr(0, 8), "content-")) {
                out += "MIME-Version: 1.0\r\n";   // before the content fields
                mime_version = true;
            }
            if (mail_iequal(n, "content-transfer-encoding")) {
                if (cte && !cte_written) {
                    out += "Content-Transfer-Encoding: ";
                    out += cte;
                    out += "\r\n";
                    cte_written = true;
                }
                continue;
            }
            if (skip_type && mail_iequal(n, "content-type")) {
                continue;
            }
            if (!o.write_bcc && mail_iequal(n, "bcc")) {
                continue;
            }
            field(f);
        }
        if (!mime_version) {
            out += "MIME-Version: 1.0\r\n";
        }
        if (cte && !cte_written) {
            out += "Content-Transfer-Encoding: ";
            out += cte;
            out += "\r\n";
        }
    }

    void MailWriter::leaf(const MailPart& p, const MailType& t, bool top) {
        MailCte cte = choose(p, t);
        static constexpr const char* Names[] = {"7bit", "8bit", "quoted-printable", "base64"};
        const bool text = t.type.starts_with("text/") || t.type.starts_with("message/");
        // 7bit, the default, is not written for a program's part (RFC 2045 §6.1)
        const char* name = Names[int(cte)];
        if (cte == MailCte::seven && !mail_find(p, "content-transfer-encoding")) {
            name = nullptr;
        }
        head(p, top, false, name);
        out += "\r\n";
        std::string_view content = mail_content_view(p);
        switch (cte) {
            case MailCte::seven:
            case MailCte::eight:
                lines(content);
                break;
            case MailCte::qp: {
                QpEncoder e;
                e.binary = !text;
                e.feed(reinterpret_cast<const uint8_t*>(content.data()), content.size(), out);
                e.finish(out);
                break;
            }
            case MailCte::base64:
                base64_lines(content);
                break;
        }
    }

    void MailWriter::multipart_head(const MailPart& p, const MailType& t, bool top, Boundary& b) {
        head(p, top, b.rebuild, nullptr);
        if (b.rebuild) {
            std::string value = t.type;
            for (auto& q : t.params) {
                if (q.name != "boundary") {
                    mail_write_param(value, q.name, q.value);
                }
            }
            value += "; boundary=\"";
            value += b.text;
            value += '"';
            mail_fold_field(out, "Content-Type", value);
        }
        out += "\r\n";
    }

    void MailWriter::tree(const MailPart& root, std::vector<Boundary>& bounds, std::vector<Region>& regions) {
        struct Open {
            const MailPart* p;   // kept by the root
            size_t next;         // the part written next
            size_t bound;        // its boundary in bounds
            size_t body;         // where its body starts in out
        };
        std::vector<Open> open;
        size_t multiparts = 0;   // in the order they are met, the same at every attempt
        const MailPart* at = &root;
        bool top = true;
        for (;;) {
            MailType t = mail_type(*at);
            if (!at->parts.empty()) {
                const size_t k = multiparts++;
                if (k == bounds.size()) {
                    // the program's boundary while it is one (and the field
                    // as it came, when it came so), else one drawn
                    Boundary b;
                    const std::string* given = t.param("boundary");
                    if (given && !given->empty() && given->size() <= 70) {
                        b.text = *given;
                        if (auto f = mail_find(*at, "content-type"); f && !f->raw) {
                            b.rebuild = true;
                        }
                    } else {
                        b.text = "=_";
                        mail_random(b.text, 28);
                        b.rebuild = true;
                    }
                    bounds.push_back(std::move(b));
                }
                multipart_head(*at, t, top, bounds[k]);
                open.push_back(Open{at, 0, k, out.size()});
            } else if (at->message) {
                head(*at, top, false, nullptr);
                out += "\r\n";
                at = at->message.get();
                top = false;
                continue;
            } else {
                leaf(*at, t, top);
            }
            // the next part of the innermost multipart open, those done closed
            at = nullptr;
            while (!open.empty()) {
                Open& o = open.back();
                const std::string& b = bounds[o.bound].text;
                if (o.next > 0) {
                    out += "\r\n";   // after the part before
                }
                if (o.next < o.p->parts.size()) {
                    out += "--";
                    out += b;
                    out += "\r\n";
                    at = o.p->parts[o.next++].get();
                    top = false;
                    break;
                }
                out += "--";
                out += b;
                out += "--\r\n";
                regions.push_back(Region{o.bound, o.body, out.size(), o.p->parts.size()});
                open.pop_back();
            }
            if (!at) {
                return;
            }
        }
    }

    size_t MailWriter::collisions(std::vector<Boundary>& bounds, const std::vector<Region>& regions, size_t from) const {
        // The lines of the text that start with "--", each as many of its
        // bytes as a boundary of each length (and "--") takes, sorted: a
        // multipart's boundary is right when the lines in its body that
        // start with "--" and it are its own delimiters alone, one a part
        // and the closing one. One pass over the text and a sort, never a
        // scan of a body for each multipart around it (a body holds the
        // multiparts inside it: depth times the text)
        // (found by memchr of '-': a base64 body holds none, so the pass over
        // an attachment is the library's search, not a test a byte)
        std::vector<size_t> starts;
        const char* const text = out.data();
        const size_t size = out.size();
        for (size_t i = from; i + 1 < size;) {
            const void* q = std::memchr(text + i, '-', size - 1 - i);
            if (!q) {
                break;
            }
            const size_t j = size_t(static_cast<const char*>(q) - text);
            if (text[j + 1] == '-' && (j == from || text[j - 1] == '\n')) {
                starts.push_back(j);
            }
            i = j + 1;
        }
        std::vector<size_t> lengths;
        for (auto& b : bounds) {
            lengths.push_back(b.text.size());
        }
        std::sort(lengths.begin(), lengths.end());
        lengths.erase(std::unique(lengths.begin(), lengths.end()), lengths.end());
        // the line starts whose first 2 + n bytes are compared, by place
        std::vector<size_t> lines;
        size_t wrong = 0;
        for (size_t n : lengths) {
            lines.clear();
            for (size_t x : starts) {
                if (x + 2 + n <= out.size()) {
                    lines.push_back(x);
                }
            }
            const std::string* text = &out;
            std::sort(lines.begin(), lines.end(), [text, n](size_t a, size_t b) {
                const std::string_view ha = std::string_view(*text).substr(a, 2 + n), hb = std::string_view(*text).substr(b, 2 + n);
                return ha != hb ? ha < hb : a < b;
            });
            struct ByHead {
                const std::string* out;
                size_t n;
                bool operator()(size_t a, const std::string& v) const noexcept { return std::string_view(*out).substr(a, 2 + n) < v; }
                bool operator()(const std::string& v, size_t a) const noexcept { return v < std::string_view(*out).substr(a, 2 + n); }
            };
            for (const Region& r : regions) {
                Boundary& b = bounds[r.bound];
                if (b.text.size() != n) {
                    continue;
                }
                std::string needle = "--";
                needle += b.text;
                auto [lo, hi] = std::equal_range(lines.begin(), lines.end(), needle, ByHead{text, n});
                // within the body, the delimiter's bytes inside it
                auto first = std::lower_bound(lo, hi, r.body);
                auto last = std::lower_bound(first, hi, r.end - std::min(r.end, 2 + n) + 1);
                if (size_t(last - first) != r.parts + 1) {
                    b.wrong = true;
                    ++wrong;
                }
            }
        }
        return wrong;
    }

    void MailWriter::write(const MailPart& root) {
        // Written whole, then the boundaries checked in one pass; a
        // boundary found in the content is drawn again and the message
        // written again, eight times at most. The parts by an explicit
        // stack, not a call a level: a program's tree of parts nests as deep
        // as it built it (no part holds itself: mail_contains), and every
        // level is written
        const size_t from = out.size();
        std::vector<Boundary> bounds;
        std::vector<Region> regions;
        for (int attempt = 0;; ++attempt) {
            regions.clear();
            tree(root, bounds, regions);
            if (regions.empty() || collisions(bounds, regions, from) == 0 || attempt >= 8) {
                return;
            }
            for (auto& b : bounds) {
                if (b.wrong) {
                    b.text = "=_";
                    mail_random(b.text, 28);
                    b.rebuild = true;
                    b.wrong = false;
                }
            }
            out.resize(from);
        }
    }

    auto MailParser::held(std::string_view piece) -> slice<const byte> {
        const size_t at = size_t(piece.data() - input.data());
        if (held_copy.empty() || at < held_at || at + piece.size() > held_at + held_copy.size()) {
            held_copy = mail_bytes(piece);
            held_at = at;
        }
        return slice<const byte>(held_copy.as_slice(at - held_at, piece.size()));
    }

    tracked_ptr<MailPart> MailParser::tree() {
        tracked_ptr<MailPart> root = make_tracked<MailPart>();
        std::vector<Open> open;   // the multiparts whose parts are being read, outermost first
        Entity at{root.get(), 0, input.size(), 0, 0};
        for (;;) {
            if (entity(at, open)) {
                continue;   // the message inside it
            }
            if (failed || !next_part(open, at)) {
                return root;
            }
        }
    }

    bool MailParser::entity(Entity& at, std::vector<Open>& open) {
        MailPart* const p = at.p;   // kept by the root, which every part is linked to as it is made
        const std::string_view data = input.substr(at.begin, at.size);
        const uint64_t offset = at.offset;
        const size_t depth = at.depth;
        const std::string_view head_room = data.substr(0, std::min(data.size(), l.max_header_bytes + 1));
        size_t i = 0;
        if (depth == 0 && head_room.starts_with("From ") && head_room.find_first_not_of(" \t", 4) != std::string_view::npos
            && head_room[head_room.find_first_not_of(" \t", 4)] != ':') {
            // an mbox's separator line before the head
            size_t nl = head_room.find('\n');
            i = nl == std::string_view::npos ? head_room.size() : nl + 1;
        }
        size_t body = std::string_view::npos;
        size_t last = SIZE_MAX;
        // the field being read: its value from after the colon to the end
        // of its last continuation line, made into a string once when
        // the field ends (a value grown by each continuation line was a
        // copy of all of it per line: quadratic in a head of folds)
        size_t value_from = 0, value_to = 0;
        bool folded = false;
        auto finish = [&] {
            if (last == SIZE_MAX || !folded) {
                return;
            }
            // the lines joined by CRLF, each without its own CR, as the
            // wire has them whatever line breaks the input used
            const std::string_view range = head_room.substr(value_from, value_to - value_from);
            std::string v;
            v.reserve(range.size() + range.size() / 16 + 2);
            size_t a = 0;
            for (;;) {
                size_t nl = range.find('\n', a);
                size_t e = nl == std::string_view::npos ? range.size() : nl;
                size_t le = e > a && range[e - 1] == '\r' ? e - 1 : e;
                v.append(range.substr(a, le - a));
                if (nl == std::string_view::npos) {
                    break;
                }
                v += "\r\n";
                a = nl + 1;
            }
            p->fields[last].value = string(v);
            p->fields[last].plain = false;
            folded = false;
        };
        while (i < head_room.size()) {
            size_t nl = head_room.find('\n', i);
            if (nl == std::string_view::npos) {
                if (head_room.size() > l.max_header_bytes) {
                    failed.emplace(errc::limit_exceeded, offset + i, "header block too large");
                    return false;
                }
                nl = head_room.size();   // the last line, without its break
            }
            std::string_view line = head_room.substr(i, nl - i);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (line.empty()) {
                body = std::min(nl + 1, data.size());
                break;
            }
            if (mail_wsp(line.front())) {
                if (last != SIZE_MAX) {
                    value_to = i + line.size();   // the line without its CR
                    folded = true;
                }
                i = nl + 1;
                continue;
            }
            size_t colon = line.find(':');
            std::string_view name = colon == std::string_view::npos ? std::string_view() : line.substr(0, colon);
            while (!name.empty() && mail_wsp(name.back())) {
                name.remove_suffix(1);   // obs-optional: "Subject :"
            }
            if (!mail_field_name_ok(name)) {
                body = i;   // a line that is not a field: the body starts here
                break;
            }
            finish();
            // a one-line value "name: text" is kept as its text, the space
            // after the colon left out (MailField::plain): its ends tested
            // alone, as the trim reads them (a CR inside a line is text the
            // unfolding keeps); a fold found on the next line makes finish()
            // take the whole range again
            const std::string_view after = line.substr(colon + 1);
            const bool plain = after.size() >= 2 && after[0] == ' ' && !mail_wsp(after[1]) && after[1] != '\r'
                            && !mail_wsp(after.back()) && after.back() != '\r';
            p->fields.push_back(MailField{string(name), string(plain ? after.substr(1) : after), true, true, plain});
            last = p->fields.size() - 1;
            value_from = i + colon + 1;
            value_to = i + line.size();
            i = nl + 1;
        }
        finish();
        if (body == std::string_view::npos) {
            if (head_room.size() > l.max_header_bytes) {
                failed.emplace(errc::limit_exceeded, offset + std::min(i, head_room.size()), "header block too large");
                return false;
            }
            body = data.size();
        }
        std::string_view content = data.substr(std::min(body, data.size()));
        const uint64_t content_at = offset + body;
        MailType t = mail_type(*p);
        if (t.type.starts_with("multipart/")) {
            const std::string* b = t.param("boundary");
            if (b && !b->empty()) {
                // the first delimiter: at the start or after a line break;
                // with none the body is read as a leaf's
                std::string needle = "--";
                needle += *b;
                for (size_t from = 0;;) {
                    size_t k = content.find(needle, from);
                    if (k == std::string_view::npos) {
                        break;
                    }
                    if (k == 0 || content[k - 1] == '\n') {
                        bool close = false;
                        const size_t line_end = delimiter_end(content, k, *b, close);
                        if (line_end != std::string_view::npos) {
                            open.push_back(Open{p, size_t(content.data() - input.data()), content.size(), content_at, std::move(needle), line_end, depth, close, t.type == "multipart/digest"});
                            return false;   // its parts next, from the stack
                        }
                    }
                    from = k + 1;
                }
            }
        }
        std::string cte;
        if (auto f = mail_find(*p, "content-transfer-encoding")) {
            cte = mail_lowered(mail_field_structured(*f));
        }
        if ((t.type == "message/rfc822" || t.type == "message/global") && cte != "base64" && cte != "quoted-printable") {
            if (depth + 1 > l.max_depth) {
                failed.emplace(errc::depth_limit, content_at, "messages nested too deep");
                return false;
            }
            p->message_text = held(content);   // before the messages inside it, which view its copy
            p->message = make_tracked<MailPart>();
            p->message->linked = true;
            at = Entity{p->message.get(), size_t(content.data() - input.data()), content.size(), content_at, depth + 1};
            return true;
        }
        if (cte == "base64") {
            std::string out;
            mail_base64(content, out);
            p->content = mail_bytes(out);
        } else if (cte == "quoted-printable") {
            QpDecoder d;
            d.lenient = true;
            std::string out;
            d.feed(reinterpret_cast<const uint8_t*>(content.data()), content.size(), out);
            d.finish(out);
            p->content = mail_bytes(out);
        } else {
            p->content = mail_bytes(content);
        }
        return false;
    }

    size_t MailParser::delimiter_end(std::string_view s, size_t at, std::string_view b, bool& close) noexcept {
        size_t k = at + 2 + b.size();
        close = false;
        if (s.substr(k, 2) == "--") {
            close = true;
            k += 2;
        }
        while (k < s.size() && mail_wsp(s[k])) {
            ++k;
        }
        if (k == s.size()) {
            return k;
        }
        if (s[k] == '\n') {
            return k + 1;
        }
        if (s[k] == '\r' && k + 1 < s.size() && s[k + 1] == '\n') {
            return k + 2;
        }
        if (s[k] == '\r' && k + 1 == s.size()) {
            return s.size();
        }
        return std::string_view::npos;
    }

    namespace {
        // A delimiter line's key ends at its last byte that is no space, tab
        // or CR: what delimiter_end lets follow a boundary is made of those
        bool mail_key_tail(char c) noexcept {
            return mail_wsp(c) || c == '\r';
        }

        std::string_view mail_key_of(std::string_view t) noexcept {
            size_t r = t.size();
            while (r > 0 && mail_key_tail(t[r - 1])) {
                --r;
            }
            return t.substr(0, r);
        }

        // The order of a key against a and then tail (a close's key, b and
        // "--", compared without being made)
        int mail_key_order(std::string_view key, std::string_view a, std::string_view tail) noexcept {
            const size_t n = std::min(key.size(), a.size());
            if (const int c = key.substr(0, n).compare(a.substr(0, n)); c != 0 || key.size() <= a.size()) {
                return c != 0 ? c : key.size() < a.size() ? -1 : int(tail.empty() ? 0 : -1);
            }
            return key.substr(a.size()).compare(tail);
        }
    }

    void MailParser::index_lines() {
        // Every line start that begins with "--" (found by memchr of '-', as
        // the writer's check finds them), filed once by its key: its text
        // after the "--" to its line feed without the spaces, tabs and CRs at
        // its end. Every delimiter the search of a part finds is among the
        // lines of its boundary's key (next_delimiter), each checked by that
        // search's own test
        const char* const text = input.data();
        const size_t size = input.size();
        for (size_t i = 0; i + 1 < size;) {
            const void* q = std::memchr(text + i, '-', size - 1 - i);
            if (!q) {
                break;
            }
            const size_t j = size_t(static_cast<const char*>(q) - text);
            i = j + 1;
            if (text[j + 1] != '-' || (j > 0 && text[j - 1] != '\n')) {
                continue;
            }
            const void* nl = std::memchr(text + j + 2, '\n', size - j - 2);
            const size_t e = nl ? size_t(static_cast<const char*>(nl) - text) : size;
            const size_t line = e - j - 2;
            const size_t key = mail_key_of(std::string_view(text + j + 2, line)).size();
            if (key <= UINT32_MAX) {   // a longer key is no boundary's: a field holds fewer bytes
                lines.push_back(DelimiterLine{uint64_t(j), uint32_t(key), uint32_t(std::min<size_t>(line, UINT32_MAX))});
            }
            i = nl ? e + 1 : size;
        }
        std::sort(lines.begin(), lines.end(), [text](const DelimiterLine& a, const DelimiterLine& b) {
            const std::string_view ka(text + a.at + 2, a.key), kb(text + b.at + 2, b.key);
            return ka != kb ? ka < kb : a.at < b.at;
        });
    }

    size_t MailParser::next_delimiter(const Open& o, std::string_view s, std::string_view b, size_t from, size_t& end, bool& close) {
        if (!lines_made) {
            index_lines();
            lines_made = true;
        }
        // The lines a delimiter of b can be: of the key of b without its
        // spaces, tabs and CRs at the end (b and what delimiter_end lets
        // follow it), and of the key b and "--" (a close). A boundary that
        // holds a LF (RFC 2046 has none) is looked for by the text before
        // it, a line of exactly that text. The candidates from place
        // o.begin + from on, of both keys, in their order in the input, each
        // checked by the search's own test: "--" and b at a line start, then
        // delimiter_end
        const char* const text = input.data();
        const uint64_t lo = o.begin + std::max<size_t>(from, 1);
        const uint64_t hi = o.begin + s.size();
        const size_t lf = b.find('\n');
        const std::string_view head = b.substr(0, lf);
        const std::string_view plain = mail_key_of(head);
        auto key_of = [text](const DelimiterLine& x) noexcept {
            return std::string_view(text + x.at + 2, x.key);
        };
        auto first = [&](std::string_view a, std::string_view tail) {
            return std::lower_bound(lines.begin(), lines.end(), lo, [&](const DelimiterLine& x, uint64_t at) noexcept {
                const int c = mail_key_order(key_of(x), a, tail);
                return c != 0 ? c < 0 : x.at < at;
            });
        };
        auto in = [&](std::vector<DelimiterLine>::const_iterator it, std::string_view a, std::string_view tail) {
            return it != lines.end() && it->at < hi && mail_key_order(key_of(*it), a, tail) == 0;
        };
        const bool closes = lf == std::string_view::npos;   // a close's line holds all of b
        auto x = first(plain, {});
        auto y = closes ? first(b, "--") : lines.end();
        for (;;) {
            const bool hx = in(x, plain, {});
            const bool hy = closes && in(y, b, "--");
            if (!hx && !hy) {
                return std::string_view::npos;
            }
            const bool take_x = hx && (!hy || x->at <= y->at);
            const DelimiterLine& d = take_x ? *x : *y;
            if (take_x) {
                ++x;
            } else {
                ++y;
            }
            if (!closes && d.size != head.size()) {
                continue;   // the line's text is not the boundary's up to its LF
            }
            const size_t k = size_t(d.at - o.begin);
            if (s.size() - k < 2 + b.size() || s.compare(k + 2, b.size(), b) != 0) {
                continue;   // the key's line, not b's: another tail of spaces, tabs or CRs
            }
            const size_t e = delimiter_end(s, k, b, close);
            if (e != std::string_view::npos) {
                end = e;
                return k;
            }
        }
    }

    bool MailParser::next_part(std::vector<Open>& open, Entity& at) {
        while (!open.empty()) {
            Open& o = open.back();
            if (o.close) {
                open.pop_back();
                continue;
            }
            if (o.depth + 1 > l.max_depth) {
                failed.emplace(errc::depth_limit, o.offset + o.line_end, "parts nested too deep");
                return false;
            }
            if (++parts > l.max_parts) {
                failed.emplace(errc::limit_exceeded, o.offset + o.line_end, "too many parts");
                return false;
            }
            const std::string_view s = input.substr(o.begin, o.size);
            const std::string_view b = std::string_view(o.needle).substr(2);
            // the next delimiter; the line break before it is its own
            size_t start = o.line_end;
            size_t next_end = 0;
            bool next_close = false;
            const size_t next = next_delimiter(o, s, b, start, next_end, next_close);
            size_t stop = next == std::string_view::npos ? s.size() : next - 1;
            if (next != std::string_view::npos && stop > start && s[stop - 1] == '\r') {
                --stop;
            }
            if (stop < start) {
                stop = start;
            }
            tracked_ptr child = make_tracked<MailPart>();
            child->default_rfc822 = o.digest;
            mail_link(o.p->parts, child);
            at = Entity{child.get(), o.begin + start, stop - start, o.offset + start, o.depth + 1};
            if (next == std::string_view::npos) {
                o.close = true;   // no closing delimiter: the last part runs to the end
            } else {
                o.line_end = next_end;
                o.close = next_close;
            }
            return true;
        }
        return false;
    }

    expected<email, error> mail_parse(std::string_view data, const email::limits& l) {
        MailParser parser{l, data};
        auto root = parser.tree();
        if (parser.failed) {
            return unexpected(*parser.failed);
        }
        return MailAccess::make(root);
    }
}

namespace sgcl::inline v1::encoding {
    optional<email::address> email::from() const {
        auto list = _addresses("from");
        if (list.empty()) {
            return nullopt;
        }
        return list.front();
    }

    vector<email::address> email::_addresses(std::string_view name) const {
        vector<address> out;
        for (auto& f : _root->fields) {
            if (!detail::mail_iequal(f.name.as_string_view(), name)) {
                continue;
            }
            std::vector<detail::MailMailbox> list;
            if (detail::mail_address_list(detail::mail_field_structured(f), list, nullptr)) {
                for (auto& m : list) {
                    out.push_back(address(string(m.name), string(m.addr)));
                }
            }
        }
        return out;
    }

    email& email::_add_address(const char* name, const address& a) {
        std::string text;
        detail::mail_write_mailbox(a.name().as_string_view(), a.addr().as_string_view(), true, text);
        if (auto f = detail::mail_find(*_root, name)) {
            std::string v = detail::mail_field_structured(*f);
            if (!v.empty()) {
                v += ", ";
            }
            v += text;
            detail::mail_set(*_root, string(name), string(v), false);
        } else {
            _root->fields.push_back(detail::MailField{string(name), string(text), false});
        }
        return *this;
    }

    email& email::_add_addresses(const char* name, string_view list) {
        auto parsed = address::parse_list(list);
        if (!parsed) {
            throw invalid_argument("sgcl::encoding::email: not an address list");
        }
        for (auto& a : *parsed) {
            _add_address(name, a);
        }
        return *this;
    }

    // A text of the program given to a setter is a mistake of the program
    // when it is no address: invalid_argument, as the setters of a list
    // (_add_addresses) refuse theirs; the literal constructor of address
    // throws parse's bad_expected_access instead
    email& email::set_from(string_view text) {
        auto a = address::parse(text);
        if (!a) {
            throw invalid_argument("sgcl::encoding::email::address: not an address");
        }
        return set_from(*a);
    }

    email& email::set_from(const address& a) {
        std::string text;
        detail::mail_write_mailbox(a.name().as_string_view(), a.addr().as_string_view(), true, text);
        detail::mail_set(*_root, string("From"), string(text), false);
        _from_changed();
        return *this;
    }

    vector<email::part> email::attachments() const {
        vector<tracked_ptr<detail::MailPart>> found;
        detail::mail_collect_attachments(_root, found);
        vector<part> out;
        for (auto& p : found) {
            out.push_back(part(p));
        }
        return out;
    }

    email& email::set_body(const part& p) {
        detail::MailPieces none;
        tracked_ptr<detail::MailPart> top = p._p;
        // the body's own parts and message taken: none may hold the root
        if (top != _root && detail::mail_contains(top, _root.get())) {
            throw invalid_argument("sgcl::encoding::email::set_body: the part holds this message's body (a cycle)");
        }
        if (top == _root) {
            return *this;   // its own body: nothing changes (its Content-* fields kept)
        }
        size_t kept = 0;
        for (size_t i = 0; i < _root->fields.size(); ++i) {
            auto& f = _root->fields[i];
            if (f.name.size() >= 8 && detail::mail_iequal(f.name.as_string_view().substr(0, 8), "content-")) {
                continue;
            }
            if (kept != i) {
                _root->fields[kept] = _root->fields[i];
            }
            ++kept;
        }
        _root->fields.resize(kept);
        for (auto& f : top->fields) {
            _root->fields.push_back(f);
        }
        _root->content = top->content;
        _root->message_text = top->message_text;
        _root->parts = top->parts;
        _root->message = top->message;
        return *this;
    }

    string email::to_string(const write_options& o) const {
        std::string out;
        size_t estimate = 512;
        for (auto& p : _root->parts) {
            estimate += p->content.size() * 4 / 3 + 256;
        }
        estimate += _root->content.size() * 4 / 3;
        out.reserve(estimate);
        detail::MailWriter w{out, o};
        w.write(*_root);
        return string(out);
    }

    vector<byte> email::part::content() const {
        if (_p->content.empty() && !_p->message_text.empty()) {
            return vector<byte>(_p->message_text.begin(), _p->message_text.end());
        }
        return _p->content;
    }

    expected<email, email::error> email::parse(string_view text, const limits& l) {
        return detail::mail_parse(text, l);
    }

    expected<email, email::error> email::parse(span<const byte> data, const limits& l) {
        return detail::mail_parse(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()), l);
    }

    expected<email, email::error> email::parse(const io::reader& in, const limits& l) {
        auto all = detail::read_bounded(in, l.max_size);   // max_size + 1 bytes at most read and held
        if (!all) {
            return unexpected(std::move(all.error()));
        }
        return detail::mail_parse(all->as_string_view(), l);
    }

    expected<email, email::error> email::load(string_view path, const limits& l) {
        auto all = io::read_file(path);
        if (!all) {
            return unexpected(detail::file_error(all.error()));
        }
        return detail::mail_parse(detail::mail_view(*all), l);
    }

    string email::to_string() const {
        return to_string(write_options());
    }

    expected<email, email::error> email::parse(string_view text) {
        return detail::mail_parse(text, limits());
    }

    expected<email, email::error> email::parse(span<const byte> data) {
        return parse(data, limits());
    }

    expected<email, email::error> email::parse(const io::reader& in) {
        return parse(in, limits());
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        void mail_link(vector<tracked_ptr<MailPart>>& parts, const tracked_ptr<MailPart>& c) noexcept {
            c->linked = true;
            parts.push_back(c);
        }

        void mail_check_name(const string& name) {
            if (!mail_field_name_ok(name.as_string_view()) || name.size() > 900) {
                throw invalid_argument("sgcl::encoding::email: invalid header name");
            }
        }

        string mail_raw(std::string_view value) {
            std::string v = " ";
            v += value;
            return string(v);
        }
    }

    email::email()
    : _root(make_tracked<detail::MailPart>()) {
        _init();
    }

    email& email::add_header(const string& name, const string& value) {
        detail::mail_check_name(name);
        _root->fields.push_back(detail::MailField{name, value, false});
        return *this;
    }

    email& email::remove_header(string_view name) {
        detail::mail_remove(*_root, name);
        return *this;
    }

    email& email::set_subject(const string& text) {
        detail::mail_set(*_root, string("Subject"), text, false);
        return *this;
    }

    email& email::set_date(const time::datetime& t) {
        detail::mail_set(*_root, string("Date"), t.format(time::email), false);
        return *this;
    }

    email& email::set_text(string_view text) {
        detail::mail_restructure(_root, [&](detail::MailPieces& pc) { pc.text = detail::mail_text_leaf("plain", text); });
        return *this;
    }

    email& email::set_html(string_view html) {
        detail::mail_restructure(_root, [&](detail::MailPieces& pc) { pc.html = detail::mail_text_leaf("html", html); });
        return *this;
    }

    email::email(tracked_ptr<detail::MailPart> root) noexcept
    : _root(std::move(root)) {
    }

    void email::_from_changed() {
        if (_root->generated_id) {
            detail::mail_set(*_root, string("Message-ID"), detail::mail_new_id(*_root), false);
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::_make(string_view content_type, std::string_view content, bool text) -> tracked_ptr<detail::MailPart> {
        if (detail::mail_has_ctl(content_type)) {
            throw invalid_argument("sgcl::encoding::email::part: a content type with a control character");
        }
        std::vector<detail::MailParam> params;
        std::string type = detail::mail_parse_params(content_type, params);
        if (type.find('/') == std::string::npos || !detail::mail_token(type.substr(0, type.find('/'))) ||
            !detail::mail_token(type.substr(type.find('/') + 1))) {
            throw invalid_argument("sgcl::encoding::email::part: not a media type");
        }
        for (auto& p : params) {
            if (!detail::mail_token(p.name)) {
                throw invalid_argument("sgcl::encoding::email::part: a parameter's name that is no token");
            }
        }
        std::string value = type;
        bool charset = false;
        for (auto& p : params) {
            detail::mail_write_param(value, p.name, p.value);
            charset |= p.name == "charset";
        }
        if (type.starts_with("text/") && !charset) {
            value += "; charset=utf-8";
        }
        tracked_ptr p = make_tracked<detail::MailPart>();
        p->fields.push_back(detail::MailField{string("Content-Type"), detail::mail_raw(value), true});
        if (!type.starts_with("multipart/")) {
            p->content = text && type.starts_with("text/") ? detail::mail_crlf(content) : detail::mail_bytes(content);
        }
        return p;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::set_content_id(string_view id) -> part& {
        std::string v(detail::mail_trim(id));
        if (v.size() >= 2 && v.front() == '<' && v.back() == '>') {
            v = v.substr(1, v.size() - 2);
        }
        // a msg-id's inside (RFC 5322 §3.6.4): no control character,
        // white space or angle bracket, which would end it or the line
        bool bad = v.empty();
        for (char c : v) {
            bad |= detail::mail_ctl(c) || c == ' ' || c == '\t' || c == '<' || c == '>';
        }
        if (bad) {
            throw invalid_argument("sgcl::encoding::email::part::set_content_id: not a Content-ID");
        }
        detail::mail_set(*_p, string("Content-ID"), detail::mail_raw("<" + v + ">"), true);
        std::string name = detail::mail_filename(*_p);
        detail::mail_set(*_p, string("Content-Disposition"), detail::mail_disposition_value("inline", name), true);
        return *this;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::set_filename(string_view name) -> part& {
        std::string d = detail::mail_disposition(*_p);
        detail::mail_set(*_p, string("Content-Disposition"), detail::mail_disposition_value(d.empty() ? "attachment" : d, name), true);
        return *this;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::remove_header(string_view name) -> part& {
        detail::mail_remove(*_p, name);
        return *this;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::add_header(const string& name, const string& value) -> part& {
        detail::mail_check_name(name);
        _p->fields.push_back(detail::MailField{name, value, false});
        return *this;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::set_header(const string& name, const string& value) -> part& {
        detail::mail_check_name(name);
        detail::mail_set(*_p, name, value, false);
        return *this;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::headers() const -> vector<pair<string, string>> {
        vector<pair<string, string>> out;
        for (auto& f : _p->fields) {
            out.push_back(pair<string, string>(f.name, detail::mail_field_string(f)));
        }
        return out;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::header_all(string_view name) const -> vector<string> {
        vector<string> out;
        for (auto& f : _p->fields) {
            if (detail::mail_iequal(f.name.as_string_view(), name)) {
                out.push_back(detail::mail_field_string(f));
            }
        }
        return out;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::header(string_view name) const -> string {
        if (auto f = detail::mail_find(*_p, name)) {
            return detail::mail_field_string(*f);
        }
        return string();
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::message() const -> optional<email> {
        if (_p->message) {
            return email(_p->message);
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::add(const part& p) -> part& {
        if (detail::mail_contains(p._p, _p.get())) {
            throw invalid_argument("sgcl::encoding::email::part::add: the part is this one or holds it (a cycle)");
        }
        detail::mail_link(_p->parts, p._p);
        return *this;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::parts() const -> vector<part> {
        vector<part> out;
        for (auto& c : _p->parts) {
            out.push_back(part(c));
        }
        return out;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::content_id() const -> string {
        if (auto f = detail::mail_find(*_p, "content-id")) {
            std::string v = detail::mail_field_structured(*f);
            if (v.size() >= 2 && v.front() == '<' && v.back() == '>') {
                v = v.substr(1, v.size() - 2);
            }
            return string(v);
        }
        return string();
    }
}

namespace sgcl::inline v1::encoding {
    auto email::part::param(string_view name) const -> string {
        auto t = detail::mail_type(*_p);
        if (auto v = t.param(detail::mail_lowered(name))) {
            return string(*v);
        }
        return string();
    }
}

namespace sgcl::inline v1::encoding {
    auto email::address::parse_list(string_view text) -> expected<vector<address>, error> {
        std::vector<detail::MailMailbox> list;
        size_t at = 0;
        if (!detail::mail_address_list(text, list, &at)) {
            return unexpected(error(errc::syntax, at, "invalid address"));
        }
        vector<address> out;
        for (auto& m : list) {
            out.push_back(address(string(m.name), string(m.addr)));
        }
        return out;
    }
}

namespace sgcl::inline v1::encoding {
    auto email::address::parse(string_view text) -> expected<address, error> {
        std::vector<detail::MailMailbox> list;
        size_t at = 0;
        if (!detail::mail_address_list(text, list, &at) || list.size() != 1) {
            if (list.size() > 1) {
                return unexpected(error(errc::syntax, 0, "more than one address"));
            }
            const bool blank = detail::mail_trim(text).empty();
            return unexpected(error(errc::syntax, blank ? text.size() : at, blank ? "no address" : "invalid address"));
        }
        return address(string(list.front().name), string(list.front().addr));
    }
}

namespace sgcl::inline v1::encoding {
    auto email::address::to_string() const -> string {
        std::string out;
        detail::mail_write_mailbox(_name.as_string_view(), _addr.as_string_view(), false, out);
        return string(out);
    }
}

namespace sgcl::inline v1::encoding {
    auto email::address::domain() const -> string {
        auto at = _addr.as_string_view().rfind('@');
        return at == std::string_view::npos ? string() : string(_addr.as_string_view().substr(at + 1));
    }
}

namespace sgcl::inline v1::encoding {
    auto email::address::local_part() const -> string {
        auto at = _addr.as_string_view().rfind('@');
        return at == std::string_view::npos ? _addr : string(_addr.as_string_view().substr(0, at));
    }
}

namespace sgcl::inline v1::encoding {
    email::address::address(string_view text) {
        *this = parse(text).value();   // bad_expected_access<encoding::error> with parse's error (RULES 4 "Literals construct")
    }
}

namespace sgcl::inline v1::encoding {
    vector<email::address> email::to() const {
        return _addresses("to");
    }

    vector<email::address> email::cc() const {
        return _addresses("cc");
    }

    vector<email::address> email::bcc() const {
        return _addresses("bcc");
    }

    vector<email::address> email::reply_to() const {
        return _addresses("reply-to");
    }

    async::task<expected<void, email::error>> email::async_save(string path, write_options o) const noexcept {
        return detail::mail_save_task(std::move(path), *this, o);
    }

    expected<void, io::error> email::write_to(const io::writer& w) const {
        return write_to(w, write_options());
    }

    expected<void, email::error> email::save(string_view path) const {
        return save(path, write_options());
    }

    expected<email, email::error> email::load(string_view path) {
        return load(path, limits());
    }
}
