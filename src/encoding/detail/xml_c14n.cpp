//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/xml_c14n.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>   // xml_c14n.h compiles after it
#include <sgcl/encoding/detail/xml_c14n.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        void c14n_remove_dots_onto(std::string& out, std::string_view in) {
            bool name_last = false;
            size_t i = 0;
            while (i < in.size()) {
                size_t j = in.find('/', i);
                if (j == std::string_view::npos) {
                    j = in.size();
                }
                const std::string_view segment = in.substr(i, j - i);
                name_last = false;
                if (segment == "..") {
                    if (out.empty()) {
                        out += "../";               // above a relative path's start: kept
                    } else if (out != "/") {         // above the root of an absolute one: nothing
                        const size_t before = out.rfind('/', out.size() - 2);
                        const size_t top = before == std::string::npos ? 0 : before + 1;
                        if (std::string_view(out).substr(top) == "../") {
                            out += "../";
                        } else {
                            out.resize(top);
                        }
                    }
                } else if (!segment.empty() && segment != ".") {
                    out.append(segment.data(), segment.size());
                    out += '/';
                    name_last = true;
                }
                i = j + 1;
            }
            if (name_last && in.back() != '/') {
                out.pop_back();
            }
        }

        std::string c14n_remove_dots(std::string_view in) {
            std::string out;
            out.reserve(in.size() + 1);
            if (!in.empty() && in[0] == '/') {
                out += '/';
            }
            c14n_remove_dots_onto(out, in);
            return out;
        }

        C14nUri c14n_split(std::string_view u) {
            C14nUri r;
            const size_t colon = u.find(':');
            const size_t first = u.find_first_of("/?#");
            if (colon != std::string_view::npos && colon > 0 && (first == std::string_view::npos || colon < first)) {
                r.scheme = std::string(u.substr(0, colon));
                r.has_scheme = true;
                u.remove_prefix(colon + 1);
            }
            if (u.starts_with("//")) {
                u.remove_prefix(2);
                const size_t end = u.find_first_of("/?#");
                r.authority = std::string(u.substr(0, end));
                r.has_authority = true;
                u.remove_prefix(end == std::string_view::npos ? u.size() : end);
            }
            const size_t hash = u.find('#');
            if (hash != std::string_view::npos) {
                r.fragment = std::string(u.substr(hash + 1));
                r.has_fragment = true;
                u = u.substr(0, hash);
            }
            const size_t q = u.find('?');
            if (q != std::string_view::npos) {
                r.query = std::string(u.substr(q + 1));
                r.has_query = true;
                u = u.substr(0, q);
            }
            r.path = std::string(u);
            return r;
        }

        std::string c14n_join(const std::string& base, const std::string& ref) {
            if (base.empty()) {
                return ref;
            }
            C14nUri b = c14n_split(base), r = c14n_split(ref), t;
            if (r.has_scheme) {
                t = r;
                t.path = c14n_remove_dots(r.path);
            } else {
                if (r.has_authority) {
                    t.authority = r.authority;
                    t.has_authority = true;
                    t.path = c14n_remove_dots(r.path);
                    t.query = r.query;
                    t.has_query = r.has_query;
                } else {
                    if (r.path.empty()) {
                        t.path = b.path;
                        t.query = r.has_query ? r.query : b.query;
                        t.has_query = r.has_query || b.has_query;
                    } else {
                        if (r.path[0] == '/') {
                            t.path = c14n_remove_dots(r.path);
                        } else {
                            // the merge: the base's path up to its last '/', or none
                            c14n_base_dots(b.path);
                            const size_t slash = b.path.rfind('/');
                            std::string merged = b.has_authority && b.path.empty() ? "/" + r.path
                                : slash == std::string::npos ? r.path : b.path.substr(0, slash + 1) + r.path;
                            t.path = c14n_remove_dots(merged);
                        }
                        t.query = r.query;
                        t.has_query = r.has_query;
                    }
                    t.authority = b.authority;
                    t.has_authority = b.has_authority;
                }
                t.scheme = b.scheme;
                t.has_scheme = b.has_scheme;
            }
            t.fragment.clear();   // a reference's fragment is left out (§2.4)
            t.has_fragment = false;
            std::string out;
            if (t.has_scheme) {
                out += t.scheme + ":";
            }
            if (t.has_authority) {
                out += "//" + t.authority;
            }
            out += t.path;
            if (t.has_query) {
                out += "?" + t.query;
            }
            if (t.has_fragment) {
                out += "#" + t.fragment;
            }
            return out;
        }

        void C14nBaseJoin::join(std::string_view ref) {
            if (_empty()) {
                _t = c14n_split(ref);    // c14n_join("", ref) is ref
                _clean = false;
                return;
            }
            C14nUri r = c14n_split(ref);
            if (r.has_scheme) {
                _t = std::move(r);
                _t.path = c14n_remove_dots(_t.path);
                _t.fragment.clear();
                _t.has_fragment = false;
                _clean = true;
                return;
            }
            if (r.has_authority) {
                _t.authority = std::move(r.authority);
                _t.has_authority = true;
                _t.path = c14n_remove_dots(r.path);
                _clean = true;
                _t.query = std::move(r.query);
                _t.has_query = r.has_query;
            } else if (r.path.empty()) {
                if (r.has_query) {
                    _t.query = std::move(r.query);
                    _t.has_query = true;
                }
            } else {
                if (r.path[0] == '/') {
                    _t.path = c14n_remove_dots(r.path);
                } else if (_t.has_authority && _t.path.empty()) {
                    _t.path = c14n_remove_dots("/" + r.path);
                } else {
                    // the merge: the path up to its last '/', or none
                    c14n_base_dots(_t.path);
                    const size_t slash = _t.path.rfind('/');
                    if (slash == std::string::npos) {
                        _t.path = c14n_remove_dots(r.path);
                    } else if (_clean) {
                        _t.path.resize(slash + 1);   // its directory form
                        c14n_remove_dots_onto(_t.path, r.path);
                    } else {
                        _t.path = c14n_remove_dots(_t.path.substr(0, slash + 1) + r.path);
                    }
                }
                _clean = true;
                _t.query = std::move(r.query);
                _t.has_query = r.has_query;
            }
            _t.fragment.clear();   // a reference's fragment is left out (§2.4)
            _t.has_fragment = false;
        }

        auto C14nBaseJoin::str() const -> std::string {
            std::string out;
            if (_t.has_scheme) {
                out += _t.scheme + ":";
            }
            if (_t.has_authority) {
                out += "//" + _t.authority;
            }
            out += _t.path;
            if (_t.has_query) {
                out += "?" + _t.query;
            }
            if (_t.has_fragment) {
                out += "#" + _t.fragment;
            }
            return out;
        }

        XmlCanonical::XmlCanonical(const xml::canonical_options& o) noexcept
        : _o(o) {
            _exclusive = o.method == xml::canonical_method::exclusive;
            for (const auto& p : o.inclusive_prefixes) {
                _inclusive.push_back(p.as_string_view() == "#default" ? std::string() : std::string(p.as_string_view()));
            }
            // sorted and each prefix once, looked up per declaration
            std::sort(_inclusive.begin(), _inclusive.end());
            _inclusive.erase(std::unique(_inclusive.begin(), _inclusive.end()), _inclusive.end());
        }

        void XmlCanonical::write_instruction(std::string& out, std::string_view target, std::string_view data) {
            out += "<?";
            out += target;
            if (!data.empty()) {
                out += ' ';
                out += data;
            }
            out += "?>";
        }

        bool XmlCanonical::run(const xml& root, std::string& out) {
            const void* apex = _o.subtree.exists() ? XmlIdentity::of(_o.subtree) : XmlIdentity::of(root);
            _excluded = _o.exclude.exists() ? XmlIdentity::of(_o.exclude) : nullptr;
            bool found_apex = false, found_excluded = _excluded == nullptr;
            _walk(root, apex, found_apex, found_excluded, out);
            return found_apex && found_excluded;
        }

        void XmlCanonical::run_under(const xml* ancestors, size_t count, const xml& apex, std::string& out) {
            _excluded = _o.exclude.exists() ? XmlIdentity::of(_o.exclude) : nullptr;
            // the ancestors give what the walk from the root would have
            // gathered above the apex: their namespace declarations and
            // xml: attributes, outermost first
            for (size_t i = 0; i < count; ++i) {
                if (XmlIdentity::of(ancestors[i]) == _excluded) {
                    return;   // the apex inside the subtree left out: nothing written
                }
                for (const auto& a : ancestors[i].attributes()) {
                    if (a.namespace_uri.as_string_view() == XmlnsUri) {
                        _push(_scope, _scope_top, _declared_prefix(a), a.value.as_string_view());
                    } else if (a.namespace_uri.as_string_view() == XmlUri) {
                        _xml_attrs.emplace_back(std::string(a.name.as_string_view()), std::string(a.value.as_string_view()));
                    }
                }
            }
            bool found_apex = false, found_excluded = true;
            _walk(apex, XmlIdentity::of(apex), found_apex, found_excluded, out);
        }

        void XmlCanonical::_walk(const xml& root, const void* apex, bool& found_apex_out, bool& found_excluded_out, std::string& out) {
            // the flags in locals for the walk (through the references they were
            // stored back at every node: the bytes written to out may alias them)
            bool found_apex = found_apex_out, found_excluded = found_excluded_out;
            struct Frame {
                xml node;
                size_t next = 0;
                size_t scope = 0;      // the size of _scope before the element's declarations
                size_t rendered = 0;   // the size of _rendered before its own
                size_t inherited = 0;  // the size of _xml_attrs before its own
                bool writing = false;  // the element is written
                bool skipped = false;  // inside the subtree left out
            };
            vector<Frame> stack;   // managed: a frame holds a node's handle
            auto enter = [&](const xml& n, bool writing_parent, bool skipped_parent) {
                const void* id = XmlIdentity::of(n);
                const bool is_apex = id == apex;
                found_apex |= is_apex;
                if (id == _excluded || skipped_parent) {
                    // left out with what is under it; walked only to find
                    // the apex, which may lie inside (then nothing is
                    // written)
                    found_excluded |= id == _excluded;
                    if (n.type() == xml::kind::element && !found_apex) {
                        Frame f;
                        f.node = n;
                        f.scope = _scope.size();
                        f.rendered = _rendered.size();
                        f.inherited = _xml_attrs.size();
                        f.skipped = true;
                        stack.push_back(std::move(f));
                    }
                    return;
                }
                const bool writing = writing_parent || is_apex;
                if (n.type() != xml::kind::element) {
                    if (writing) {
                        _leaf(n, out);
                    }
                    return;
                }
                Frame f;
                f.node = n;
                f.scope = _scope.size();
                f.rendered = _rendered.size();
                f.inherited = _xml_attrs.size();
                f.writing = writing;
                for (const auto& a : n.attributes()) {
                    if (a.namespace_uri.as_string_view() == XmlnsUri) {
                        _push(_scope, _scope_top, _declared_prefix(a), a.value.as_string_view());
                    }
                }
                if (writing) {
                    _start(n, is_apex, out);
                } else {
                    // above the subtree: the xml: attributes it may inherit
                    for (const auto& a : n.attributes()) {
                        if (a.namespace_uri.as_string_view() == XmlUri) {
                            _xml_attrs.emplace_back(std::string(a.name.as_string_view()), std::string(a.value.as_string_view()));
                        }
                    }
                }
                stack.push_back(std::move(f));
            };
            enter(root, false, false);
            while (!stack.empty()) {
                Frame& f = stack.back();
                const auto kids = f.node.children();
                if (f.next < kids.size()) {
                    const xml child = kids[f.next++];
                    enter(child, f.writing, f.skipped);
                    continue;
                }
                if (f.writing) {
                    out += "</";
                    out += f.node.name().as_string_view();
                    out += '>';
                }
                _pop_to(_scope, _scope_top, f.scope);
                _pop_to(_rendered, _rendered_top, f.rendered);
                _xml_attrs.resize(f.inherited);
                stack.pop_back();
            }
            found_apex_out = found_apex;
            found_excluded_out = found_excluded;
        }

        void XmlCanonical::_escape_text(std::string& out, std::string_view s) {
            // the runs between the bytes to escape at once, sixteen bytes a step
            const char* p = s.data();
            const char* end = p + s.size();
            for (;;) {
                const char* q = text_simd::find_first_of(p, end, text_simd::small_set('&', '<', '>', '\r'));
                out.append(p, size_t(q - p));
                if (q == end) {
                    return;
                }
                switch (*q) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    default: out += "&#xD;"; break;
                }
                p = q + 1;
            }
        }

        void XmlCanonical::_escape_attribute(std::string& out, std::string_view s) {
            const char* p = s.data();
            const char* end = p + s.size();
            for (;;) {
                const char* q = text_simd::find_first_of(p, end, text_simd::small_set('&', '<', '"', '\t', '\n', '\r'));
                out.append(p, size_t(q - p));
                if (q == end) {
                    return;
                }
                switch (*q) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '"': out += "&quot;"; break;
                    case '\t': out += "&#x9;"; break;
                    case '\n': out += "&#xA;"; break;
                    default: out += "&#xD;"; break;
                }
                p = q + 1;
            }
        }

        void XmlCanonical::_leaf(const xml& n, std::string& out) const {
            switch (n.type()) {
                case xml::kind::text:
                    _escape_text(out, n.text().as_string_view());
                    return;
                case xml::kind::comment:
                    if (_o.comments) {
                        write_comment(out, n.text().as_string_view());
                    }
                    return;
                case xml::kind::instruction: {
                    const string data = n.text();
                    write_instruction(out, n.name().as_string_view(), data.as_string_view());
                    return;
                }
                default:
                    return;
            }
        }

        void XmlCanonical::_push(std::vector<Binding>& stack, Newest& newest, std::string_view prefix, std::string_view uri) {
            auto it = newest.find(prefix);
            size_t hidden = NoBinding;
            if (it == newest.end()) {
                newest.emplace(std::string(prefix), stack.size());
            } else {
                hidden = it->second;
                it->second = stack.size();
            }
            stack.push_back(Binding{std::string(prefix), std::string(uri), hidden});
        }

        void XmlCanonical::_pop_to(std::vector<Binding>& stack, Newest& newest, size_t size) noexcept {
            while (stack.size() > size) {
                const Binding& b = stack.back();
                auto it = newest.find(b.prefix);
                if (b.hidden == NoBinding) {
                    newest.erase(it);
                } else {
                    it->second = b.hidden;
                }
                stack.pop_back();
            }
        }

        auto XmlCanonical::_in_scope(std::string_view prefix) const noexcept -> std::string_view {
            if (const Binding* b = _newest(_scope, _scope_top, prefix)) {
                return b->uri;
            }
            return prefix == "xml" ? XmlUri : std::string_view();
        }

        void XmlCanonical::_start(const xml& e, bool apex, std::string& out) {
            // the namespace declarations to render, by the method; each
            // prefix considered once
            std::vector<pair<std::string, std::string>> declare;
            auto consider = [&](std::string_view prefix) {
                if (prefix == "xml") {
                    return;
                }
                const std::string_view uri = _in_scope(prefix);
                // what the nearest written ancestor rendered; none for
                // nothing ("" the empty default counts as rendered only
                // when written)
                const Binding* before = _newest(_rendered, _rendered_top, prefix);
                if (uri.empty()) {
                    // an empty default is written only to undo a rendered one
                    if (prefix.empty() && before && !before->uri.empty()) {
                        declare.emplace_back(std::string(), std::string());
                    }
                    return;
                }
                if (!before || before->uri != uri) {
                    declare.emplace_back(std::string(prefix), std::string(uri));
                }
            };
            const string name = e.name();
            if (_exclusive) {
                // visibly utilized: the element's prefix, its attributes';
                // and the prefixes of InclusiveNamespaces in scope, as the
                // inclusive method renders them. Sorted and each taken
                // once: a tag of many attributes of one prefix is not
                // their number squared.
                std::vector<std::string_view> wanted;
                wanted.push_back(_prefix_of(name.as_string_view()));
                for (const auto& a : e.attributes()) {
                    if (a.namespace_uri.as_string_view() == XmlnsUri) {
                        continue;
                    }
                    const std::string_view p = _prefix_of(a.name.as_string_view());
                    if (!p.empty()) {
                        wanted.push_back(p);
                    }
                }
                if (apex) {
                    for (const auto& p : _inclusive) {
                        if (p.empty() || _newest(_scope, _scope_top, p)) {
                            wanted.push_back(p);
                        }
                    }
                } else {
                    // below the apex a listed prefix the element does
                    // not declare is in scope as its written parent
                    // rendered it: only its own declarations are
                    // looked at, so that a long list is not walked
                    // for every element
                    for (const auto& a : e.attributes()) {
                        if (a.namespace_uri.as_string_view() == XmlnsUri) {
                            const std::string_view p = _declared_prefix(a);
                            if (std::binary_search(_inclusive.begin(), _inclusive.end(), p)) {
                                wanted.push_back(p);
                            }
                        }
                    }
                }
                std::sort(wanted.begin(), wanted.end());
                wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
                for (std::string_view p : wanted) {
                    consider(p);
                }
            } else if (apex) {
                // every namespace in scope; the default too
                for (const auto& [prefix, at] : _scope_top) {
                    consider(prefix);
                }
                if (!_scope_top.contains(std::string_view())) {
                    consider(std::string_view());
                }
            } else {
                // below the apex: what the element declares itself
                // (each prefix once: an attribute is not in a tag twice);
                // the rest is in scope as its written parent rendered it
                for (const auto& a : e.attributes()) {
                    if (a.namespace_uri.as_string_view() == XmlnsUri) {
                        consider(_declared_prefix(a));
                    }
                }
            }
            std::sort(declare.begin(), declare.end());
            // the attributes: the element's, and on the apex of a subtree
            // the xml: ones it inherits (1.0: all of them; 1.1: lang and
            // space, and base joined; exclusive: none)
            struct Attr {
                std::string uri, local, qname, value;
            };
            std::vector<Attr> attrs;
            for (const auto& a : e.attributes()) {
                if (a.namespace_uri.as_string_view() == XmlnsUri) {
                    continue;
                }
                std::string q(a.name.as_string_view());
                const size_t colon = q.find(':');
                attrs.push_back(Attr{std::string(a.namespace_uri.as_string_view()), colon == std::string::npos ? q : q.substr(colon + 1), q, std::string(a.value.as_string_view())});
            }
            if (apex && !_exclusive && !_xml_attrs.empty()) {
                const bool v11 = _o.method == xml::canonical_method::c14n_1_1;
                // the element's own attribute names, and the nearest
                // value of each inherited name, through indexes (the
                // names are views of the tree and of _xml_attrs, which
                // stay as they are while the tag is written)
                sgcl::detail::KeyIndex own;
                for (const auto& a : e.attributes()) {
                    own.insert(a.name.as_string_view(), 0);
                }
                sgcl::detail::KeyIndex seen;
                std::vector<pair<std::string_view, std::string_view>> nearest;
                std::vector<std::string_view> bases;
                for (const auto& [q, v] : _xml_attrs) {
                    if (q == "xml:base") {
                        bases.push_back(v);
                    }
                    auto [at, fresh] = seen.insert(std::string_view(q), nearest.size());
                    if (fresh) {
                        nearest.emplace_back(q, v);
                    } else {
                        nearest[at].second = v;
                    }
                }
                for (const auto& [q, v] : nearest) {
                    if (own.contains(q)) {
                        continue;
                    }
                    if (v11 && q != "xml:lang" && q != "xml:space") {
                        continue;
                    }
                    attrs.push_back(Attr{std::string(XmlUri), std::string(q.substr(4)), std::string(q), std::string(v)});
                }
                if (v11 && !bases.empty()) {
                    // xml:base fixup: the omitted ancestors' bases joined,
                    // then the apex's own over them (C14nBaseJoin)
                    C14nBaseJoin base;
                    for (const auto& b : bases) {
                        base.join(b);
                    }
                    Attr* own_base = nullptr;
                    for (auto& a : attrs) {
                        if (a.qname == "xml:base") {
                            own_base = &a;
                        }
                    }
                    if (own_base) {
                        base.join(own_base->value);
                        own_base->value = base.str();
                    } else {
                        attrs.push_back(Attr{std::string(XmlUri), "base", "xml:base", base.str()});
                    }
                }
            }
            std::sort(attrs.begin(), attrs.end(), [](const Attr& a, const Attr& b) {
                return a.uri != b.uri ? a.uri < b.uri : a.local < b.local;
            });
            out += '<';
            out += e.name().as_string_view();
            for (const auto& [prefix, uri] : declare) {
                out += prefix.empty() ? " xmlns=\"" : " xmlns:" + prefix + "=\"";
                _escape_attribute(out, uri);
                out += '"';
                _push(_rendered, _rendered_top, prefix, uri);
            }
            for (const auto& a : attrs) {
                out += ' ';
                out += a.qname;
                out += "=\"";
                _escape_attribute(out, a.value);
                out += '"';
            }
            out += '>';
        }
    }

    string xml::canonical(const canonical_options& o) const {
        std::string out;
        detail::XmlCanonical c(o);
        if (!exists() || !c.run(*this, out)) {
            if (!exists() && !o.subtree.exists() && !o.exclude.exists()) {
                return string();
            }
            throw invalid_argument("sgcl::encoding::xml::canonical: a subtree or an exclusion that is no node of this tree");
        }
        return string(out);
    }

    namespace detail {
        string xml_canonical_under(const xml* ancestors, size_t count, const xml& node, const xml::canonical_options& o) {
            std::string out;
            XmlCanonical c(o);
            c.run_under(ancestors, count, node, out);
            return string(out);
        }
    }

    expected<string, xml::error> xml::canonicalize(const string& document, const canonical_options& o) {
        if (o.subtree.exists() || o.exclude.exists()) {
            throw invalid_argument("sgcl::encoding::xml::canonicalize: a subtree or an exclusion names a node of another tree");
        }
        options read;
        read.keep_whitespace = true;
        read.keep_comments = o.comments;
        reader r(document, read);
        std::string out;
        std::string node;
        detail::XmlCanonical c(o);
        bool after = false;   // the root was written
        while (auto n = r.read()) {
            if (n->is_element()) {
                c.run(*n, out);
                after = true;
                continue;
            }
            if (n->type() != kind::comment && n->type() != kind::instruction) {
                continue;
            }
            node.clear();
            c.document_node(*n, node);
            if (after) {
                out += '\n';
                out += node;
            } else {
                out += node;
                out += '\n';
            }
        }
        if (r.last_error()) {
            return unexpected<error>(*r.last_error());
        }
        return string(out);
    }

    namespace detail {
        expected<string, xml::error> xml_canonical_document(const string& document, const xml& root, const xml::canonical_options& o) {
            xml::options read;
            read.keep_whitespace = true;
            read.keep_comments = o.comments;
            xml::reader r(document, read);
            std::string before, after, node;
            bool past_root = false;
            while (auto t = r.peek()) {
                if (t->type() == xml::token::kind::start_element) {
                    if (!r.skip()) {
                        break;
                    }
                    past_root = true;
                    continue;
                }
                r.next();
                const bool comment = t->type() == xml::token::kind::comment && o.comments;
                const bool instruction = t->type() == xml::token::kind::instruction && t->name().as_string_view() != "xml";
                if (!comment && !instruction) {
                    continue;   // white space, the XML declaration, the DOCTYPE
                }
                node.clear();
                if (comment) {
                    XmlCanonical::write_comment(node, t->text().as_string_view());
                } else {
                    XmlCanonical::write_instruction(node, t->name().as_string_view(), t->text().as_string_view());
                }
                if (past_root) {
                    after += '\n';
                    after += node;
                } else {
                    before += node;
                    before += '\n';
                }
            }
            if (r.last_error()) {
                return unexpected<xml::error>(*r.last_error());
            }
            xml::canonical_options whole = o;
            whole.subtree = xml();
            return string(before + std::string(root.canonical(whole).as_string_view()) + after);
        }
    }

    optional<xml::canonical_options> xml::canonical_algorithm(string_view uri) noexcept {
        struct Known {
            std::string_view uri;
            canonical_method method;
            bool comments;
        };
        static constexpr Known Algorithms[] = {
            {"http://www.w3.org/TR/2001/REC-xml-c14n-20010315", canonical_method::c14n_1_0, false},
            {"http://www.w3.org/TR/2001/REC-xml-c14n-20010315#WithComments", canonical_method::c14n_1_0, true},
            {"http://www.w3.org/2006/12/xml-c14n11", canonical_method::c14n_1_1, false},
            {"http://www.w3.org/2006/12/xml-c14n11#WithComments", canonical_method::c14n_1_1, true},
            {"http://www.w3.org/2001/10/xml-exc-c14n#", canonical_method::exclusive, false},
            {"http://www.w3.org/2001/10/xml-exc-c14n#WithComments", canonical_method::exclusive, true},
        };
        for (const auto& k : Algorithms) {
            if (k.uri == uri) {
                canonical_options o;
                o.method = k.method;
                o.comments = k.comments;
                return o;
            }
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::encoding::detail {
    std::string_view XmlCanonical::_prefix_of(std::string_view qname) noexcept {
        const size_t colon = qname.find(':');
        return colon == std::string_view::npos ? std::string_view() : qname.substr(0, colon);
    }
}

namespace sgcl::inline v1::encoding::detail {
    std::string_view XmlCanonical::_declared_prefix(const xml::attr& a) noexcept {
        std::string_view name = a.name.as_string_view();
        return name == "xmlns" ? std::string_view() : name.substr(6);
    }
}

namespace sgcl::inline v1::encoding::detail {
    auto XmlCanonical::_newest(const std::vector<Binding>& stack, const Newest& newest, std::string_view prefix) noexcept -> const Binding* {
        auto it = newest.find(prefix);
        return it == newest.end() ? nullptr : &stack[it->second];
    }
}

namespace sgcl::inline v1::encoding::detail {
    void XmlCanonical::write_comment(std::string& out, std::string_view text) {
        out += "<!--";
        out += text;
        out += "-->";
    }
}

namespace sgcl::inline v1::encoding::detail {
    void c14n_base_dots(std::string& path) {
        if (path == ".." || std::string_view(path).ends_with("/..")) {
            path += '/';
        }
    }
}
