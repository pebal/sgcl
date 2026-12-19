//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// problem.h (RFC 9457), response_writer::problem and request::accepts
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/net/http/request.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/error.h>
#include <src/net/http/detail/negotiate.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net::http {
    namespace detail {
        namespace {
            bool standard_member(std::string_view k) noexcept {
                return k == "type" || k == "title" || k == "status" || k == "detail" || k == "instance";
            }

            // What an element of an extension may be called: an NCName of
            // Namespaces in XML (XML 1.0 §2.3's Name without ":", which
            // would be a prefix no declaration binds) of the ASCII letters,
            // digits and "_-." (a non-ASCII name left out: not every
            // character past ASCII is a name character; the problem_fuzz
            // harness found "ac:ounts")
            bool xml_name(std::string_view n) noexcept {
                if (n.empty()) {
                    return false;
                }
                auto start = [](unsigned char c) {
                    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
                };
                if (!start((unsigned char)n[0])) {
                    return false;
                }
                for (unsigned char c : n.substr(1)) {
                    if (!(start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
                        return false;
                    }
                }
                // a name beginning "xml" in any case is reserved (§2.3)
                return !(n.size() >= 3 && (n[0] | 32) == 'x' && (n[1] | 32) == 'm' && (n[2] | 32) == 'l');
            }

            void xml_text(std::string& out, std::string_view s) {
                for (char c : s) {
                    switch (c) {
                        case '<': out += "&lt;"; break;
                        case '>': out += "&gt;"; break;
                        case '&': out += "&amp;"; break;
                        default:
                            // the controls XML 1.0 has no place for: left out
                            if ((unsigned char)c < 0x20 && c != '\t' && c != '\n' && c != '\r') {
                                break;
                            }
                            out += c;
                    }
                }
            }

            void xml_element(std::string& out, std::string_view name, std::string_view text) {
                out += '<';
                out += name;
                out += '>';
                xml_text(out, text);
                out += "</";
                out += name;
                out += '>';
            }

            // A JSON value as elements of the format, walked with a stack of
            // its own (the value may be the program's copy of a peer's
            // document: no recursion its depth chooses)
            void xml_value(std::string& out, std::string_view name, const encoding::json& value) {
                struct Frame {
                    const encoding::json* v;
                    size_t next;
                    std::string_view name;
                    bool opened;
                };
                std::vector<Frame> stack;
                stack.push_back(Frame{&value, 0, name, false});
                while (!stack.empty()) {
                    Frame& f = stack.back();
                    const encoding::json& v = *f.v;
                    if (!f.opened) {
                        f.opened = true;
                        out += '<';
                        out += f.name;
                        out += '>';
                        if (!v.is_array() && !v.is_object()) {
                            if (v.is_string()) {
                                xml_text(out, v.as_string().as_string_view());
                            } else if (!v.is_null()) {
                                xml_text(out, v.to_string().as_string_view());
                            }
                        }
                    }
                    bool pushed = false;
                    if (v.is_array()) {
                        auto el = v.elements();
                        if (f.next < el.size()) {
                            const encoding::json* child = &el[f.next++];
                            stack.push_back(Frame{child, 0, std::string_view("i"), false});
                            pushed = true;
                        }
                    } else if (v.is_object()) {
                        auto ms = v.members();
                        while (f.next < ms.size() && !xml_name(ms[f.next].key.as_string_view())) {
                            ++f.next;
                        }
                        if (f.next < ms.size()) {
                            const auto& m = ms[f.next++];
                            stack.push_back(Frame{&m.value, 0, m.key.as_string_view(), false});
                            pushed = true;
                        }
                    }
                    if (!pushed) {
                        out += "</";
                        out += stack.back().name;
                        out += '>';
                        stack.pop_back();
                    }
                }
            }

            std::string_view title_of(const problem& p, int code) noexcept {
                if (p.title.empty() && (p.type.empty() || p.type == "about:blank")) {
                    return reason(code);
                }
                return p.title.as_string_view();
            }

            // Whether the request's Accept prefers the XML form
            bool wants_xml(const RequestImpl* req) noexcept {
                if (!req) {
                    return false;
                }
                static constexpr std::string_view offers[4] = {"application/problem+json", "application/json", "application/problem+xml",
                                                               "application/xml"};
                return best_media(req->fields, offers, 4) >= 2;
            }

            // The pointer and the detail of a binding error's path: "/age:
            // is not int" → "#/age", "is not int"; "body" → none
            void split_path(const string& path, std::string& pointer, std::string& detail) {
                const std::string_view p = path.as_string_view();
                if (p.empty() || p.front() != '/') {
                    detail = std::string(p);
                    return;
                }
                const size_t colon = p.find(": ");
                pointer = "#";
                // a URI fragment: the pointer's bytes past the unreserved
                // and the sub-delims of RFC 3986 percent-encoded (RFC 6901 §6)
                const std::string_view ptr = p.substr(0, colon);
                static constexpr char hex[] = "0123456789ABCDEF";
                for (unsigned char c : ptr) {
                    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || std::string_view("-._~!$&'()*+,;=:@/").find(char(c)) != std::string_view::npos) {
                        pointer += char(c);
                    } else {
                        pointer += '%';
                        pointer += hex[c >> 4];
                        pointer += hex[c & 15];
                    }
                }
                if (colon != std::string_view::npos) {
                    detail = std::string(p.substr(colon + 2));
                }
            }
        }

        // The text of a problem in either form
        string problem_text(const problem& p, int code, bool xml) {
            if (xml) {
                std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<problem xmlns=\"urn:ietf:rfc:7807\">";
                xml_element(out, "type", p.type.empty() ? std::string_view("about:blank") : p.type.as_string_view());
                const std::string_view title = title_of(p, code);
                if (!title.empty()) {
                    xml_element(out, "title", title);
                }
                if (!p.detail.empty()) {
                    xml_element(out, "detail", p.detail.as_string_view());
                }
                if (code > 0) {
                    xml_element(out, "status", std::to_string(code));
                }
                if (!p.instance.empty()) {
                    xml_element(out, "instance", p.instance.as_string_view());
                }
                if (p.extensions.is_object()) {
                    for (auto& m : p.extensions.members()) {
                        if (!standard_member(m.key.as_string_view()) && xml_name(m.key.as_string_view())) {
                            xml_value(out, m.key.as_string_view(), m.value);
                        }
                    }
                }
                out += "</problem>";
                return string(std::string_view(out));
            }
            encoding::json::builder b;
            b.set("type", p.type.empty() ? string("about:blank") : p.type);
            const std::string_view title = title_of(p, code);
            if (!title.empty()) {
                b.set("title", string(title));
            }
            if (code > 0) {
                b.set("status", code);
            }
            if (!p.detail.empty()) {
                b.set("detail", p.detail);
            }
            if (!p.instance.empty()) {
                b.set("instance", p.instance);
            }
            if (p.extensions.is_object()) {
                for (auto& m : p.extensions.members()) {
                    if (!standard_member(m.key.as_string_view())) {
                        b.set(m.key, m.value);
                    }
                }
            }
            return b.build().to_string();
        }

        int binding_status(const io::error& e) noexcept {
            const error_code c = e.code();
            if (c.category() == encoding::encoding_category()) {
                switch (encoding::errc(c.value())) {
                    case encoding::errc::type_mismatch:
                    case encoding::errc::out_of_range:
                    case encoding::errc::missing_field:
                    case encoding::errc::unknown_field:
                    case encoding::errc::invalid_value:
                    case encoding::errc::unsupported_value:
                    case encoding::errc::field_count:
                        return status::unprocessable_content;
                    default:
                        return status::bad_request;
                }
            }
            if (c == net::make_error_code(net::errc::body_too_large)) {
                return status::content_too_large;
            }
            return status::bad_request;
        }
    }

    problem problem::from(const io::error& e) {
        problem p;
        p.status = detail::binding_status(e);
        std::string pointer, detail;
        detail::split_path(e.path(), pointer, detail);
        if (p.status == status::unprocessable_content) {
            encoding::json::builder item;
            if (!pointer.empty()) {
                item.set("pointer", string(std::string_view(pointer)));
            }
            item.set("detail", string(std::string_view(detail.empty() ? e.message().as_string_view() : std::string_view(detail))));
            encoding::json::builder errors;
            errors.push_back(item.build());
            encoding::json::builder ext;
            ext.set("errors", errors.build());
            p.extensions = ext.build();
        } else {
            p.detail = e.message();
        }
        return p;
    }

    auto problem::parse(string_view text) noexcept -> expected<problem, encoding::error> {
        auto j = encoding::json::parse(text);
        if (!j) {
            return unexpected(j.error());
        }
        if (!j->is_object()) {
            return unexpected(encoding::error(encoding::errc::type_mismatch, 0, string("a problem is a JSON object")));
        }
        problem p;
        encoding::json::builder rest;
        for (auto& m : j->members()) {
            const std::string_view k = m.key.as_string_view();
            if (k == "type" || k == "title" || k == "detail" || k == "instance") {
                if (!m.value.is_string()) {
                    continue;   // §3.1: a member of the wrong type is ignored
                }
                string v = m.value.as_string();
                (k == "type" ? p.type : k == "title" ? p.title : k == "detail" ? p.detail : p.instance) = v;
            } else if (k == "status") {
                if (auto s = encoding::detail::number_int(m.value); s && *s >= 100 && *s <= 999 && m.value.is_integer()) {
                    p.status = int(*s);
                }
            } else {
                rest.set(m.key, m.value);
            }
        }
        if (rest.size()) {
            p.extensions = rest.build();
        }
        return p;
    }

    string problem::to_json(int code) const {
        return detail::problem_text(*this, code ? code : status, false);
    }

    string problem::to_xml(int code) const {
        return detail::problem_text(*this, code ? code : status, true);
    }

    void response_writer::problem(int code) {
        problem(code, http::problem());
    }

    void response_writer::problem(int code, const http::problem& p) {
        set_status(code);
        if (_impl->ended) {
            return;
        }
        const bool xml = detail::wants_xml(_impl->request.get());
        if (!_impl->head_sent) {
            _impl->file = io::file();
            _impl->has_file = false;
            _impl->body.release();
            _impl->fields.erase("Content-Length");
            _impl->fields.set("Content-Type", xml ? "application/problem+xml" : "application/problem+json");
        }
        const string text = detail::problem_text(p, code, xml);
        _impl->body.append(text.as_string_view());
    }

    void response_writer::problem(const io::error& binding_error) {
        const http::problem p = http::problem::from(binding_error);
        problem(p.status, p);
    }

    string request::accepts(std::initializer_list<string> offered) const {
        const int i = detail::best_media(_impl->fields, offered.begin(), offered.size());
        return i < 0 ? string() : offered.begin()[i];
    }

    string request::accepts(const vector<string>& offered) const {
        const int i = detail::best_media(_impl->fields, offered.data(), offered.size());
        return i < 0 ? string() : offered[size_t(i)];
    }

    string request::accepts_language(const vector<string>& offered) const {
        const int i = detail::best_language(_impl->fields, offered.data(), offered.size());
        return i < 0 ? string() : offered[size_t(i)];
    }

    vector<string> request::accepts_languages(const vector<string>& offered) const {
        vector<string> out;
        int idx[256];
        const size_t n = std::min<size_t>(offered.size(), 256);
        const int m = detail::best_languages(_impl->fields, offered.data(), n, idx);
        out.reserve(size_t(m));
        for (int i = 0; i < m; ++i) {
            out.push_back(offered[size_t(idx[i])]);
        }
        return out;
    }

    time_point request::received_at() const noexcept {
        return _impl->received;
    }
}
