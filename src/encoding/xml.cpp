//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/xml.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/collected_array.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/encoding/xml_state.h>
#include <src/encoding/detail/flush_turn.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        namespace {
            // The first `a` or `b` in [p, e), e when neither stands there: the
            // checks of a section, a comment and an instruction in one scan
            // (package 1599)
            SGCL_INLINE_HOT const char* find_either(const char* p, const char* e, char a, char b) noexcept {
                return text_simd::find_if(
                    p, e,
#if defined(SGCL_TEXT_SIMD)
                    [a, b](text_simd::Bytes16 v) { return v.eq(uint8_t(a)) | v.eq(uint8_t(b)); },
#else
                    nullptr,
#endif
                    [a, b](uint8_t c) { return c == uint8_t(a) || c == uint8_t(b); });
            }

            // Whether `t` holds `first` followed by `second` ("--", "?>"), and
            // whether it holds a carriage return, in one scan
            struct PairAndReturn {
                bool pair = false;
                bool cr = false;
            };

            PairAndReturn pair_and_return(std::string_view t, char first, char second) noexcept {
                PairAndReturn r;
                const char* p = t.data();
                const char* e = p + t.size();
                while ((p = find_either(p, e, first, '\r')) != e) {
                    if (*p == '\r') {
                        r.cr = true;
                    } else if (p + 1 < e && p[1] == second) {
                        r.pair = true;
                        return r;
                    }
                    ++p;
                }
                return r;
            }
        }

        void XmlOut::start(std::string_view name, bool held) noexcept {
            if (_stopped) {
                return;
            }
            uint8_t kind = xml_qname_kind(name);
            if (!(kind & XmlNamePlain)) [[unlikely]] {
                if (!kind) {
                    return _fail_qname(name);
                }
                if (!held && xml_xmlns_element(name)) {
                    return _fail_xmlns(name, std::string_view(), nullptr);
                }
            }
            _close_tag();
            _break(_open.size());
            if (_stopped) [[unlikely]] {
                return;   // the text passed the limit at the line: the levels given back, none taken (DESIGN 1418, round 3)
            }
            out += '<';
            out += name;
            if (held) {
                _open.push_back(Level{name.data(), 0, name.size()});
            } else {
                _open.push_back(Level{nullptr, _names.size(), name.size()});
                _names.append(name.data(), name.size());
            }
            _tag_open = true;
            _attributes_at = _names.size();
            _attribute_count = 0;
            _more_attributes.clear();
            _any = true;
        }

        void XmlOut::blank_cdata(std::string_view t) noexcept {
            cdata(t);
        }

        void XmlOut::cdata(std::string_view t) noexcept {
            if (_stopped) {
                return;
            }
            _close_tag();
            if (!_open.empty()) {
                _open.back().mixed = true;
            }
            _any = true;
            // "]]>" split inside a section, across two; a carriage return
            // between two sections as &#xD; (a read makes one inside a section
            // a line feed, XML 1.0 2.11), found by the scan that cleans the
            // text, which stops at it. A section opens before the first byte it
            // holds; a text of no piece but its returns, or an empty one, still
            // has its section
            bool open = false;
            bool any = false;
            auto open_section = [&] {
                if (!open) {
                    out += "<![CDATA[";
                    open = true;
                    any = true;
                }
            };
            auto clean = [&](const char* p, const char* e) {
                while (p < e) {
                    const char* run = text_simd::find_if(
                        p, e,
#if defined(SGCL_TEXT_SIMD)
                        [](text_simd::Bytes16 v) { return v.below_or_high(0x20).but_not(v.eq('\t') | v.eq('\n')); },
#else
                        nullptr,
#endif
                        [](uint8_t b) { return b >= 0x80 || (b < 0x20 && b != '\t' && b != '\n'); });
                    if (run != p) {
                        open_section();
                        out.append(p, size_t(run - p));
                        p = run;
                    }
                    if (p == e) {
                        break;
                    }
                    if (*p == '\r') {
                        if (open) {
                            out += "]]>";
                            open = false;
                        }
                        out += "&#xD;";
                        ++p;
                    } else {
                        open_section();
                        p += _character(p, e);
                    }
                }
            };
            size_t from = 0;
            for (;;) {
                const size_t at = t.find("]]>", from);
                if (at == std::string_view::npos) {
                    clean(t.data() + from, t.data() + t.size());
                    break;
                }
                clean(t.data() + from, t.data() + at + 2);
                out += "]]><![CDATA[";
                from = at + 2;
            }
            if (!any) {
                open_section();
            }
            if (open) {
                out += "]]>";
            }
        }

        void XmlOut::comment(std::string_view t) noexcept {
            if (_stopped) {
                return;
            }
            const PairAndReturn found = pair_and_return(t, '-', '-');
            if (found.pair || (!t.empty() && t.back() == '-')) {
                return _fail(errc::syntax, "a comment cannot hold \"--\" or end with '-'");
            }
            // a read makes a carriage return a line feed (XML 1.0 2.11), and
            // a comment has no character reference to keep one
            if (found.cr) {
                return _fail(errc::syntax, "a comment cannot hold a carriage return");
            }
            _close_tag();
            _break(_open.size());
            if (_stopped) [[unlikely]] {
                return;
            }
            out += "<!--";
            _clean(t);
            out += "-->";
            _content();
        }

        void XmlOut::instruction(std::string_view target, std::string_view data) noexcept {
            if (_stopped) {
                return;
            }
            if (!xml_ncname(target) || (target.size() == 3 && (target[0] | 0x20) == 'x' && (target[1] | 0x20) == 'm' && (target[2] | 0x20) == 'l')) {
                return _fail(errc::syntax, "'" + std::string(target) + "' cannot be the target of an instruction");
            }
            const PairAndReturn found = pair_and_return(data, '?', '>');
            if (found.pair) {
                return _fail(errc::syntax, "an instruction's data cannot hold \"?>\"");
            }
            // as a comment's: no character reference keeps a carriage return
            if (found.cr) {
                return _fail(errc::syntax, "an instruction's data cannot hold a carriage return");
            }
            if (!data.empty() && xml_space(data[0])) {
                return _fail(errc::syntax, "an instruction's data cannot start with white space");
            }
            _close_tag();
            _break(_open.size());
            if (_stopped) [[unlikely]] {
                return;
            }
            out += "<?";
            out += target;
            if (!data.empty()) {
                out += ' ';
                _clean(data);
            }
            out += "?>";
            _content();
        }

        SGCL_COLD void XmlOut::_fail_xmlns(std::string_view name, std::string_view value, const char* wrong) noexcept {
            if (!wrong) {
                return _fail(errc::syntax, "'" + std::string(name) + "': an element with the prefix xmlns");
            }
            _fail(errc::syntax, std::string(name) + "=\"" + std::string(value) + "\": " + wrong);
        }

        // A stop here (the limit passed) gives the levels back as every stop
        // does (_fail): each caller (start, comment, instruction, end) tests
        // _stopped after it and returns before it reads or takes a level, or
        // writes (DESIGN 1418, round 3)
        void XmlOut::_break(size_t level) noexcept {
            if (!_indent) {
                return;
            }
            if (out.size() > limit) [[unlikely]] {
                return _stop_too_long();
            }
            if (_open.empty() || level == 0) {
                if (_any) {
                    out += '\n';
                }
                return;
            }
            if (_open.back().mixed) {
                return;
            }
            if (level == _open.size()) {
                _open.back().content = true;
            }
            out += '\n';
            out.append(size_t(_indent) * level, ' ');
        }

        void XmlOut::_escape(std::string_view t, bool attribute) noexcept {
            const char* p = t.data();
            const char* e = p + t.size();
            uint8_t plain = attribute ? XmlValue : XmlText;
            while (p < e) {
                // the bytes the table passes, but '>': sixteen at a time
                const char* run = text_simd::find_if(
                    p, e,
#if defined(SGCL_TEXT_SIMD)
                    [&](text_simd::Bytes16 v) {
                        return attribute ? v.below_or_high(0x20) | v.eq('<') | v.eq('&') | v.eq('"') | v.eq('\'') | v.eq('>')
                                         : v.below_or_high(0x20).but_not(v.eq('\t') | v.eq('\n')) | v.eq('<') | v.eq('&') | v.eq(']') | v.eq('>');
                    },
#else
                    nullptr,
#endif
                    [&](uint8_t b) { return !(XmlBytes[b] & plain) || b == '>'; });
                out.append(p, size_t(run - p));
                p = run;
                if (p >= e) {
                    break;
                }
                char c = *p;
                switch (c) {
                    case '<': out += "&lt;"; ++p; continue;
                    case '>': out += "&gt;"; ++p; continue;
                    case '&': out += "&amp;"; ++p; continue;
                    case '"': out += attribute ? "&quot;" : "\""; ++p; continue;
                    case '\'': out += '\''; ++p; continue;
                    case ']': out += ']'; ++p; continue;
                    case '\r': out += "&#xD;"; ++p; continue;
                    case '\n': out += attribute ? "&#xA;" : "\n"; ++p; continue;
                    case '\t': out += attribute ? "&#x9;" : "\t"; ++p; continue;
                    default: break;
                }
                p += _character(p, e);
            }
        }

        void XmlOut::_clean(std::string_view t) noexcept {
            const char* p = t.data();
            const char* e = p + t.size();
            while (p < e) {
                const char* run = text_simd::find_if(
                    p, e,
#if defined(SGCL_TEXT_SIMD)
                    [](text_simd::Bytes16 v) { return v.below_or_high(0x20).but_not(v.eq('\t') | v.eq('\n') | v.eq('\r')); },
#else
                    nullptr,
#endif
                    [](uint8_t b) { return b >= 0x80 || (b < 0x20 && b != '\t' && b != '\n' && b != '\r'); });
                out.append(p, size_t(run - p));
                p = run;
                if (p < e) {
                    p += _character(p, e);
                }
            }
        }

        size_t XmlOut::_character(const char* p, const char* e) noexcept {
            if (uint8_t(*p) < 0x80) {
                out += "\xEF\xBF\xBD";
                return 1;
            }
            auto r = xml_rune(p, e);
            if (!r.width || !xml_char(r.c)) {
                out += "\xEF\xBF\xBD";
                return r.width ? r.width : 1;
            }
            out.append(p, r.width);
            return r.width;
        }

        namespace {
            // A kept block lent to the writing's block of the same kind, and
            // the block given back out of it into the kept one, kept when its
            // room is KeepBytes at most
            template<class T, class B>
            void lend_kept(B& to, T& kept) noexcept {
                to.lend(std::move(kept.block), kept.capacity);
                kept.capacity = 0;
            }

            template<class T, class B>
            void keep_given(B& from, T& kept, size_t keep_bytes) noexcept {
                size_t capacity = 0;
                auto block = from.give_back(capacity);
                if (block && capacity * sizeof(block[0]) <= keep_bytes) {
                    kept.block = std::move(block);
                    kept.capacity = capacity;
                }
            }
        }

        XmlLent::XmlLent(XmlOut& out) noexcept
        : _out(out) {
            auto& pool = _pool();
            if (pool.count) {
                auto& kept = pool.slots[--pool.count];
                lend_kept(_out.out, kept.out);
                lend_kept(_out._names, kept.names);
                lend_kept(_out._open, kept.open);
            }
        }

        XmlLent::~XmlLent() {
            auto& pool = _pool();
            if (pool.count < KeepSlots) {
                auto& kept = pool.slots[pool.count++];
                keep_given(_out.out, kept.out, KeepBytes);
                keep_given(_out._names, kept.names, KeepBytes);
                keep_given(_out._open, kept.open, KeepBytes);
            }
        }

        auto XmlLent::_pool() noexcept -> Pool& {
            thread_local Pool pool;
            return pool;
        }

        string xml_attribute_namespace(std::string_view name, const XmlElementNode* e) noexcept {
            if (name == "xmlns" || name.starts_with("xmlns:")) {
                return string(XmlnsNamespace);
            }
            auto c = name.find(':');
            if (c == std::string_view::npos) {
                return string();
            }
            auto prefix = name.substr(0, c);
            if (prefix == "xml") {
                return string(XmlNamespace);
            }
            if (e) {
                for (auto& a : e->attributes) {
                    if (a.name.as_string_view().starts_with("xmlns:") && a.name.as_string_view().substr(6) == prefix) {
                        return a.value;
                    }
                }
                auto ec = e->name.as_string_view().find(':');
                if (ec != std::string_view::npos && e->name.as_string_view().substr(0, ec) == prefix) {
                    return e->uri;
                }
            }
            return string();
        }

        void xml_bind(XmlElementNode& e, std::string_view declaration) noexcept {
            std::string_view prefix = declaration.size() > 6 ? declaration.substr(6) : std::string_view();
            string uri;
            for (auto& a : e.attributes) {
                if (a.name.as_string_view() == declaration) {
                    uri = a.value;
                    break;
                }
            }
            auto c = e.name.as_string_view().find(':');
            if ((c == std::string_view::npos ? std::string_view() : e.name.as_string_view().substr(0, c)) == prefix) {
                e.uri = uri;
            }
            if (!prefix.empty()) {
                for (auto& a : e.attributes.unpublished()) {   // a node its maker has not published yet
                    auto ac = a.name.as_string_view().find(':');
                    if (ac != std::string_view::npos && a.name.as_string_view().substr(0, ac) == prefix) {
                        a.namespace_uri = uri;
                    }
                }
            }
        }

        tracked_ptr<XmlElementNode> xml_element_copy(const XmlElementNode& from) noexcept {
            auto e = make_tracked<XmlElementNode>();
            e->kind = uint8_t(xml::kind::element);
            e->name = from.name;
            e->local = from.local;
            e->uri = from.uri;
            return e;
        }
    }

    xml::xml(const string& name) {
        detail::xml_check_element(name);
        auto e = make_tracked<detail::XmlElementNode>();
        e->kind = uint8_t(kind::element);
        e->name = name;
        e->local = string(detail::xml_local(name.as_string_view()));
        if (name.as_string_view().starts_with("xml:")) {
            e->uri = string(detail::XmlNamespace);
        }
        _node = std::move(e);
    }

    xml xml::comment(const string& text) {
        auto v = text.as_string_view();
        if (v.find("--") != std::string_view::npos || (!v.empty() && v.back() == '-')) {
            throw invalid_argument("sgcl::encoding::xml: a comment cannot hold \"--\" or end with '-'");
        }
        if (v.find('\r') != std::string_view::npos) {
            throw invalid_argument("sgcl::encoding::xml: a comment cannot hold a carriage return");
        }
        auto n = make_tracked<detail::XmlTextNode>();
        n->kind = uint8_t(kind::comment);
        n->text = text;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    xml xml::instruction(const string& target, const string& data) {
        auto t = target.as_string_view();
        if (!detail::xml_ncname(t) || (t.size() == 3 && (t[0] | 0x20) == 'x' && (t[1] | 0x20) == 'm' && (t[2] | 0x20) == 'l')) {
            throw invalid_argument("sgcl::encoding::xml: '" + std::string(t) + "' cannot be the target of an instruction");
        }
        if (data.as_string_view().find("?>") != std::string_view::npos) {
            throw invalid_argument("sgcl::encoding::xml: an instruction's data cannot hold \"?>\"");
        }
        if (data.as_string_view().find('\r') != std::string_view::npos) {
            throw invalid_argument("sgcl::encoding::xml: an instruction's data cannot hold a carriage return");
        }
        if (!data.empty() && detail::xml_space(data.as_string_view()[0])) {
            throw invalid_argument("sgcl::encoding::xml: an instruction's data cannot start with white space");
        }
        auto n = make_tracked<detail::XmlInstructionNode>();
        n->kind = uint8_t(kind::instruction);
        n->target = target;
        n->data = data;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    xml xml::child(string_view name) const noexcept {
        auto e = detail::xml_element(_node);
        if (!e) {
            return xml();
        }
        for (auto& c : e->children) {
            auto ce = detail::xml_element(c._node);
            if (ce && _matches(ce->name.as_string_view(), ce->local, ce->uri, name)) {
                return c;
            }
        }
        return xml();
    }

    generator<xml> xml::_children(xml self, string wanted) noexcept {
        auto e = detail::xml_element(self._node);
        if (!e) {
            co_return;
        }
        for (auto& c : e->children) {
            auto ce = detail::xml_element(c._node);
            if (ce && _matches(ce->name.as_string_view(), ce->local, ce->uri, wanted.as_string_view())) {
                co_yield c;
            }
        }
    }

    xml xml::set(const string& name, const string& value) const {
        auto e = detail::xml_element(_node);
        if (!e) {
            throw invalid_argument("sgcl::encoding::xml::set: not an element");
        }
        detail::xml_check_attribute(name, value);
        auto n = detail::xml_element_copy(*e);
        size_t count = e->attributes.size();
        size_t at = count;
        for (size_t k = 0; k < count; ++k) {
            if (e->attributes[k].name == name) {
                at = k;
                break;
            }
        }
        n->attributes = detail::CollectedArray<attr>::made(at == count ? count + 1 : count, [&](size_t k) -> attr {
            if (k == count) {
                return attr{name, value, detail::xml_attribute_namespace(name.as_string_view(), e)};
            }
            return k == at ? attr{e->attributes[k].name, value, e->attributes[k].namespace_uri} : e->attributes[k];
        });
        if (detail::xml_declaration(name.as_string_view())) {
            detail::xml_bind(*n, name.as_string_view());
        }
        n->children = e->children;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    xml xml::erase(string_view name) const {
        auto e = detail::xml_element(_node);
        if (!e) {
            throw invalid_argument("sgcl::encoding::xml::erase: not an element");
        }
        size_t count = e->attributes.size();
        size_t at = count;
        for (size_t k = 0; k < count; ++k) {
            if (e->attributes[k].name == name) {
                at = k;
                break;
            }
        }
        if (at == count) {
            return *this;
        }
        auto n = detail::xml_element_copy(*e);
        if (count > 1) {
            n->attributes = detail::CollectedArray<attr>::made(count - 1, [&](size_t o) -> const attr& {
                return e->attributes[o < at ? o : o + 1];
            });
        }
        if (detail::xml_declaration(name)) {
            detail::xml_bind(*n, name);
        }
        n->children = e->children;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    bool xml::_equal(const xml& a, const xml& b) noexcept {
        std::vector<std::pair<const xml*, const xml*>> work{{&a, &b}};
        while (!work.empty()) {
            auto [x, y] = work.back();
            work.pop_back();
            if (x->_node == y->_node) {
                continue;
            }
            if (x->type() != y->type()) {
                return false;
            }
            switch (x->type()) {
                case kind::none:
                    break;
                case kind::text:
                case kind::comment:
                    if (static_cast<const detail::XmlTextNode*>(x->_node.get())->text != static_cast<const detail::XmlTextNode*>(y->_node.get())->text) {
                        return false;
                    }
                    break;
                case kind::instruction: {
                    auto p = static_cast<const detail::XmlInstructionNode*>(x->_node.get());
                    auto q = static_cast<const detail::XmlInstructionNode*>(y->_node.get());
                    if (p->target != q->target || p->data != q->data) {
                        return false;
                    }
                    break;
                }
                case kind::element: {
                    auto p = static_cast<const detail::XmlElementNode*>(x->_node.get());
                    auto q = static_cast<const detail::XmlElementNode*>(y->_node.get());
                    if (p->name != q->name || p->uri != q->uri || p->attributes.size() != q->attributes.size()
                        || p->children.size() != q->children.size()) {
                        return false;
                    }
                    // attributes in any order: sorted by name, when there are many
                    size_t n = p->attributes.size();
                    if (n <= 16) {
                        for (auto& pa : p->attributes) {
                            bool found = false;
                            for (auto& qa : q->attributes) {
                                if (pa.name == qa.name) {
                                    found = pa == qa;
                                    break;
                                }
                            }
                            if (!found) {
                                return false;
                            }
                        }
                    } else {
                        std::vector<const attr*> pa, qa;
                        for (auto& t : p->attributes) {
                            pa.push_back(&t);
                        }
                        for (auto& t : q->attributes) {
                            qa.push_back(&t);
                        }
                        auto by_name = [](const attr* l, const attr* r) { return l->name.as_string_view() < r->name.as_string_view(); };
                        std::sort(pa.begin(), pa.end(), by_name);
                        std::sort(qa.begin(), qa.end(), by_name);
                        for (size_t k = 0; k < n; ++k) {
                            if (!(*pa[k] == *qa[k])) {
                                return false;
                            }
                        }
                    }
                    for (size_t k = 0; k < p->children.size(); ++k) {
                        work.emplace_back(&p->children[k], &q->children[k]);
                    }
                    break;
                }
            }
        }
        return true;
    }

    expected<xml, xml::error> xml::_parse_with(detail::XmlReaderState& r, uint64_t& at) {
        xml root;
        while (auto n = r.read()) {
            if (n->is_element()) {
                root = std::move(*n);
                at = r._node_offset;   // the root's, for a mapping's error
            }
        }
        if (r.last_error()) {
            return unexpected<error>(*r.last_error());
        }
        return root;
    }

    async::task<expected<xml, xml::error>> xml::async_parse(io::reader in, options o) noexcept {
        detail::XmlReaderState r(in, o);   // in this frame: no handle made
        r.make_counted();   // a task's frame: the collector destroys it (DESIGN 1418)
        xml root;
        while (auto n = co_await r.co_read({})) {
            if (n->is_element()) {
                root = std::move(*n);
            }
        }
        if (r.last_error()) {
            co_return unexpected<error>(*r.last_error());
        }
        co_return root;
    }

    xml::builder& xml::builder::set(const string& name, const string& value) {
        detail::xml_check_attribute(name, value);
        for (auto& a : _attributes) {
            if (a.name == name) {
                a.value = value;
                return *this;
            }
        }
        _attributes.push_back({name, value, string()});
        return *this;
    }

    xml xml::builder::build() noexcept {
        xml base(_name);
        auto e = static_pointer_cast<detail::XmlElementNode>(const_pointer_cast<detail::XmlNode>(base._node));
        if (!_attributes.empty()) {
            // the builder's attributes and children taken over with their
            // buffers, the builder left empty (DESIGN 1069)
            e->attributes = detail::CollectedArray<xml::attr>::taken(_attributes);
            for (auto& a : e->attributes.unpublished()) {   // the node is the builder's alone yet
                a.namespace_uri = detail::xml_attribute_namespace(a.name.as_string_view(), e.get());
            }
            for (size_t k = 0; k < e->attributes.size(); ++k) {
                const string name = e->attributes[k].name;
                if (detail::xml_declaration(name.as_string_view())) {
                    detail::xml_bind(*e, name.as_string_view());
                }
            }
        }
        if (!_children.empty()) {
            e->children = detail::CollectedArray<xml>::taken(_children);
        }
        _attributes.clear();
        _children.clear();
        return base;
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        void XmlOut::attribute(std::string_view name, std::string_view value, bool held) noexcept {
            if (_stopped) {
                return;
            }
            if (!_tag_open) {
                return _fail(errc::syntax, "an attribute with no start tag open to hold it");
            }
            uint8_t kind = xml_qname_kind(name);
            if (!(kind & XmlNamePlain)) [[unlikely]] {
                if (!kind) {
                    return _fail_qname(name);
                }
                if (!held) {
                    if (const char* wrong = xml_declaration_wrong(name, value)) {
                        return _fail_xmlns(name, value, wrong);
                    }
                }
            }
            // pairwise for a few, through an index for many: a tag of a
            // hundred thousand attributes read from somewhere is not
            // 10^10 comparisons when it is written back
            const size_t count = _attribute_count;
            bool twice = false;
            if (count < AttributesInline) {
                for (size_t i = 0; i < count; ++i) {
                    twice = twice || _attribute(i) == name;
                }
            } else {
                twice = _indexed(name);
            }
            if (twice) {
                return _fail(errc::duplicate_key, "the attribute " + std::string(name) + " twice in one tag");
            }
            const Span a = held ? Span{name.data(), 0, name.size()} : Span{nullptr, _names.size(), name.size()};
            if (!held) {
                _names.append(name.data(), name.size());
            }
            if (count < AttributesInline) {
                _attributes[count] = a;
            } else {
                _more_attributes.push_back(a);
            }
            _attribute_count = count + 1;
            if (count + 1 == AttributesInline) {
                _index(4 * AttributesInline);
            } else if (count + 1 > AttributesInline) {
                if ((count + 1) * 2 > _attribute_index.size()) {
                    _index(_attribute_index.size() * 2);
                } else {
                    _index_last();
                }
            }
            out += ' ';
            out += name;
            out += "=\"";
            _escape(value, true);
            out += '"';
        }

        void XmlOut::end() noexcept {
            if (_stopped) {
                return;
            }
            if (_open.empty()) {
                return _fail(errc::mismatched_tag, "an end with no element open");
            }
            if (_tag_open) {
                out += "/>";
                _tag_open = false;
                _names.truncate(_attributes_at);   // the tag's attribute names (a held element's name is not in _names)
            } else {
                const Level& top = _open.back();
                if (top.content && !top.mixed) {
                    _break(_open.size() - 1);
                    if (_stopped) [[unlikely]] {
                        return;   // the levels given back at the stop: top no longer read (DESIGN 1418, round 3)
                    }
                }
                out += "</";
                out += _name(top);
                out += '>';
            }
            if (!_open.back().held) {
                _names.truncate(_open.back().name_at);
            }
            _open.pop_back();
            _content();
        }

        bool XmlOut::_indexed(std::string_view name) const noexcept {
            const size_t mask = _attribute_index.size() - 1;
            for (size_t s = sgcl::detail::KeyedHash{}(name) & mask;; s = (s + 1) & mask) {
                const uint32_t e = _attribute_index[s];
                if (!e) {
                    return false;
                }
                if (_attribute(e - 1) == name) {
                    return true;
                }
            }
        }

        // An attribute's position + 1 in its slot: the first free one from
        // its hash on (half the slots at most are taken). 32 bits: a tag of
        // 2^32 attributes would hold 96 GiB of their spans before
        void XmlOut::_index_last() noexcept {
            const size_t i = _attribute_count - 1;
            const size_t mask = _attribute_index.size() - 1;
            size_t s = sgcl::detail::KeyedHash{}(_attribute(i)) & mask;
            while (_attribute_index[s]) {
                s = (s + 1) & mask;
            }
            _attribute_index[s] = uint32_t(i + 1);
        }

        void XmlOut::_index(size_t slots) noexcept {
            _attribute_index.assign(slots, 0);
            const size_t mask = slots - 1;
            for (size_t i = 0; i < _attribute_count; ++i) {
                size_t s = sgcl::detail::KeyedHash{}(_attribute(i)) & mask;
                while (_attribute_index[s]) {
                    s = (s + 1) & mask;
                }
                _attribute_index[s] = uint32_t(i + 1);
            }
        }

        XmlOut::~XmlOut() {
            for (Span& a : _attributes) {
                *(const char* volatile*)&a.held = nullptr;
            }
        }

        void XmlOut::shrink_keeping(size_t keep) noexcept {
            if (!_tag_open) {
                _attribute_count = 0;
                _more_attributes.clear();
                _attribute_index.clear();
            }
            _open.shrink_keeping(keep);
            _names.shrink_keeping(keep);
            _more_attributes.shrink_keeping(keep);
            _attribute_index.shrink_keeping(keep);
        }

        void XmlOut::report(BlockReport& r) const noexcept {
            out.report(r);
            _open.report(r);
            _names.report(r);
            _more_attributes.report(r);
            _attribute_index.report(r);
        }

        void XmlOut::let_go_levels() noexcept {
            _tag_open = false;
            _attribute_count = 0;
            _open.clear_keeping(0);
            _names.clear_keeping(0);
            _more_attributes.clear_keeping(0);
            _attribute_index.clear_keeping(0);
        }

        void XmlOut::make_counted() noexcept {
            out.make_counted();
            _open.make_counted();
            _names.make_counted();
            _more_attributes.make_counted();
            _attribute_index.make_counted();
        }

        // A mistake of the program stops the writer as its stream's failure
        // does: the levels given back, depth() 0, so that the page's loop of
        // end() until the depth is 0 ends (a stopped writer's end() writes
        // nothing; RULES 3.6 e)
        void XmlOut::_fail(errc code, const std::string& what) noexcept {
            if (!failure) {
                failure = error(code, 0, string(what));
                ErrorAccess::without_place(*failure);
            }
            _stopped = true;
            let_go_levels();
        }

        void XmlOut::fail(error e) noexcept {
            if (!failure) {
                failure = std::move(e);
            }
            _stopped = true;
            let_go_levels();
        }

        SGCL_COLD void XmlOut::_stop_too_long() noexcept {
            _fail(errc::out_of_range, "a text longer than a string holds");
            too_long = true;
            out.clear();
        }

        void XmlOut::node(const xml& root) noexcept {
            struct Item {
                const XmlElementNode* element;
                size_t next;
            };
            // the open elements: 32 levels on this frame, a deeper tree's
            // in a vector (a document of a few levels allocates nothing)
            struct Items {
                Item inline_items[32];
                size_t count = 0;
                std::vector<Item> deeper;

                bool empty() const noexcept {
                    return count == 0;
                }

                Item& back() noexcept {
                    return count <= 32 ? inline_items[count - 1] : deeper[count - 33];
                }

                void push_back(const Item& i) noexcept {
                    if (count < 32) {
                        inline_items[count] = i;
                    } else {
                        deeper.push_back(i);
                    }
                    ++count;
                }

                void pop_back() noexcept {
                    if (count > 32) {
                        deeper.pop_back();
                    }
                    --count;
                }
            } stack;
            auto visit = [&](const xml& n) {
                switch (n.type()) {
                    case xml::kind::none:
                        return;
                    case xml::kind::text:
                        if (n._node->cdata) {
                            blank_cdata(static_cast<const XmlTextNode*>(n._node.get())->text.as_string_view());
                        } else {
                            text(static_cast<const XmlTextNode*>(n._node.get())->text.as_string_view());
                        }
                        return;
                    case xml::kind::comment:
                        comment(static_cast<const XmlTextNode*>(n._node.get())->text.as_string_view());
                        return;
                    case xml::kind::instruction: {
                        auto i = static_cast<const XmlInstructionNode*>(n._node.get());
                        instruction(i->target.as_string_view(), i->data.as_string_view());
                        return;
                    }
                    case xml::kind::element: {
                        auto e = static_cast<const XmlElementNode*>(n._node.get());
                        start(e->name.as_string_view(), true);   // the tree holds its names through the walk
                        for (auto& a : e->attributes) {
                            attribute(a.name.as_string_view(), a.value.as_string_view(), true);
                        }
                        stack.push_back(Item{e, 0});
                        return;
                    }
                }
            };
            visit(root);
            while (!stack.empty() && !_stopped) {
                auto& top = stack.back();
                if (top.next == top.element->children.size()) {
                    stack.pop_back();
                    end();
                    continue;
                }
                const xml& child = top.element->children[top.next++];
                visit(child);
            }
        }
    }

    optional<string> xml::attribute(string_view name) const noexcept {
        auto e = detail::xml_element(_node);
        if (!e) {
            return nullopt;
        }
        auto w = name;
        bool expanded = !w.empty() && w[0] == '{';
        for (auto& a : e->attributes) {
            if (expanded ? _matches(a.name.as_string_view(), detail::xml_local(a.name.as_string_view()), a.namespace_uri, w) : a.name.as_string_view() == w) {
                return a.value;
            }
        }
        return nullopt;
    }

    string xml::text() const {
        switch (type()) {
            case kind::none:
                return string();
            case kind::text:
            case kind::comment:
                return static_cast<const detail::XmlTextNode*>(_node.get())->text;
            case kind::instruction:
                return static_cast<const detail::XmlInstructionNode*>(_node.get())->data;
            case kind::element:
                break;
        }
        // The texts of the subtree in order, with a stack of its own
        std::string out;
        string single;
        size_t pieces = 0;
        struct Item {
            const detail::XmlElementNode* element;
            size_t next;
        };
        std::vector<Item> stack{Item{static_cast<const detail::XmlElementNode*>(_node.get()), 0}};
        while (!stack.empty()) {
            auto& top = stack.back();
            if (top.next == top.element->children.size()) {
                stack.pop_back();
                continue;
            }
            const xml& c = top.element->children[top.next++];
            if (c.type() == kind::text) {
                auto& t = static_cast<const detail::XmlTextNode*>(c._node.get())->text;
                if (pieces++ == 0) {
                    single = t;
                } else {
                    if (pieces == 2) {
                        out.assign(single.data(), single.size());
                    }
                    out.append(t.data(), t.size());
                }
            } else if (auto ce = detail::xml_element(c._node)) {
                stack.push_back(Item{ce, 0});
            }
        }
        return pieces <= 1 ? single : string(out);
    }

    xml xml::push_back(const xml& child) const {
        auto e = detail::xml_element(_node);
        if (!e) {
            throw invalid_argument("sgcl::encoding::xml::push_back: not an element");
        }
        if (!child.exists()) {
            throw invalid_argument("sgcl::encoding::xml::push_back: xml() is no node");
        }
        auto n = detail::xml_element_copy(*e);
        n->attributes = e->attributes;
        size_t count = e->children.size();
        n->children = detail::CollectedArray<xml>::made(count + 1, [&](size_t k) -> const xml& {
            return k < count ? e->children[k] : child;
        });
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    string xml::to_string(const style& s) const {
        detail::XmlOut o(s.indent);
        detail::XmlLent lent(o);   // the thread's buffers: nothing allocated but the string
        o.limit = string::max_size();
        if (s.declaration) {
            o.declaration();
        }
        o.node(*this);
        if (o.too_long) {
            throw length_error("sgcl::encoding::xml: a text longer than a string can hold");
        }
        return string(o.out.view());
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::co_skip(tracked_ptr<XmlReaderState> keep) noexcept -> async::task<bool> {
        (void)keep;   // the handle's word: the state lives while the task runs
        uint32_t depth = 0;
        SkipText text;
        for (;;) {
            bool done = false;
            bool front = co_await _async_front();
            bool r = _skip_turn(front, depth, text, done);
            if (done) {
                co_return r;
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    bool detail::XmlReaderState::skip() {
        uint32_t depth = 0;
        SkipText text;
        for (;;) {
            bool done = false;
            bool r = _skip_turn(_front(), depth, text, done);
            if (done) {
                return r;
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    bool detail::XmlReaderState::_skip_turn(bool front, uint32_t& depth, SkipText& text, bool& done) noexcept {
        if (!front) {
            done = true;
            return !last_error() && depth == 0 && text.kept(_options.keep_whitespace, false);
        }
        auto& t = *_peeked;
        if (depth == 0) {
            if (t.type() == token::kind::end_element) {
                done = true;
                return text.kept(_options.keep_whitespace, _after_start);   // _after_start: the element's whole content
            }
            if (t.type() == token::kind::text) {
                text.any = true;
                text.nonblank = text.nonblank || !std::all_of(t.text().begin(), t.text().end(), [](char c) { return detail::xml_space(c); });
                text.cdata = text.cdata || t._cdata;
                text.nonempty = text.nonempty || !t.text().empty();
                _take();
                return false;
            }
            if (_ignorable(t)) {
                _take();          // the text around it one text, as read() takes it
                return false;
            }
            if (text.kept(_options.keep_whitespace, false)) {
                done = true;
                return true;
            }
            text = SkipText();   // left out, as read() leaves it
        }
        auto k = _take().type();
        if (k == token::kind::start_element) {
            ++depth;
            return false;
        }
        if (k == token::kind::end_element) {
            --depth;
        }
        if (depth == 0) {
            done = true;
            return true;
        }
        return false;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::co_read(tracked_ptr<XmlReaderState> keep) noexcept -> async::task<optional<xml>> {
        (void)keep;   // the handle's word: the state lives while the task runs
        detail::XmlTreeBuilder<xml> b(_options);
        b.make_counted();   // held across the suspensions by the task's frame (RULES 3.6 e, DESIGN 1418)
        for (;;) {
            bool done = false;
            bool front = co_await _async_front();
            auto n = _read_turn(b, front, done);
            if (done) {
                co_return n;
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::read() -> optional<xml> {
        detail::XmlTreeBuilder<xml> b(_options);
        for (;;) {
            bool done = false;
            auto n = _read_turn(b, _front(), done);
            if (done) {
                return n;
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::_read_turn(detail::XmlTreeBuilder<xml>& b, bool front, bool& done) -> optional<xml> {
        if (!front) {
            done = true;
            if (last_error()) {
                return nullopt;
            }
            return b.open() ? nullopt : b.take_text(false);
        }
        auto& t = *_peeked;
        if (!b.open()) {
            // where the node begins: its first token, a text's first
            // piece (a comment left out inside it does not move it)
            if (!b.has_text()) {
                _node_offset = _peeked_offset;
            }
            if (t.type() == token::kind::end_element) {
                done = true;
                return b.take_text(_after_start);
            }
            if (t.type() == token::kind::text) {
                b.feed(_take());
                return nullopt;
            }
            if (_ignorable(t)) {
                // left out as a tree leaves it out: the text on both
                // sides of it is one text
                _take();
                return nullopt;
            }
            if (b.has_text()) {
                if (auto n = b.take_text(false)) {
                    done = true;
                    return n;
                }
                _node_offset = _peeked_offset;   // the white space left out: the node is this token
            }
            if (t.type() == token::kind::comment) {
                done = true;
                return xml::comment_of(_take().text());
            }
            if (t.type() == token::kind::instruction) {
                done = true;
                auto i = _take();
                return xml::instruction_of(i.name(), i.text());
            }
        }
        auto n = b.feed(_take());
        if (n) {
            done = true;
        }
        return n;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::co_peek(tracked_ptr<XmlReaderState> keep) noexcept -> async::task<optional<token>> {
        (void)keep;   // the handle's word: the state lives while the task runs
        if (!co_await _async_front()) {
            co_return nullopt;
        }
        co_return *_peeked;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::co_next(tracked_ptr<XmlReaderState> keep) noexcept -> async::task<optional<token>> {
        (void)keep;   // the handle's word: the state lives while the task runs
        if (!co_await _async_front()) {
            co_return nullopt;
        }
        co_return _take();
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::next() -> optional<token> {
        if (_typed_error) {
            return nullopt;
        }
        if (_peeked) {
            return _take();
        }
        // nothing peeked: the token made where it is returned, without
        // the moves through _peeked
        optional<token> t(std::in_place);
        for (;;) {
            auto s = _step(*t);
            if (s == Step::token) {
                _passed(*t);
                return t;
            }
            if (s != Step::more) {
                return nullopt;
            }
            _fill();
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::_async_front() noexcept -> async::task<bool> {
        if (_typed_error) {
            co_return false;
        }
        if (_peeked) {
            co_return true;
        }
        uint64_t at = _scanner.offset();
        uint32_t depth = _scanner.depth();
        const bool first = !_scanner.sniffed();
        token t;
        for (;;) {
            auto s = _step(t);
            if (s == Step::token) {
                break;
            }
            if (s != Step::more) {
                co_return false;
            }
            co_await _async_fill();
            at = _scanner.offset();
        }
        if (first) {
            at = _scanner.first_offset();
        }
        _peeked = std::move(t);
        _peeked_offset = at;
        _peeked_depth = depth;
        co_return true;
    }
}

namespace sgcl::inline v1::encoding {
    bool detail::XmlReaderState::_front() {
        if (_typed_error) {
            return false;
        }
        if (_peeked) {
            return true;
        }
        uint64_t at = _scanner.offset();
        uint32_t depth = _scanner.depth();
        const bool first = !_scanner.sniffed();   // the offset before is the front, not past a byte order mark
        token t;
        for (;;) {
            auto s = _step(t);
            if (s == Step::token) {
                break;
            }
            if (s != Step::more) {
                return false;
            }
            _fill();
            at = _scanner.offset();
        }
        if (first) {
            at = _scanner.first_offset();
        }
        _peeked = std::move(t);
        _peeked_offset = at;
        _peeked_depth = depth;
        return true;
    }
}

namespace sgcl::inline v1::encoding {
    auto detail::XmlReaderState::_async_fill() noexcept -> async::task<void> {
        if (!_in) {
            _scanner.received(expected<size_t, io::error>(size_t(0)));
            co_return;
        }
        _scanner.received(co_await _in.async_read(_scanner.room()));
    }
}

namespace sgcl::inline v1::encoding {
    bool detail::XmlReaderState::_ignorable(const token& t) const noexcept {
        switch (t.type()) {
            case token::kind::comment:
                return !_options.keep_comments;
            case token::kind::doctype:
                return true;
            case token::kind::instruction:
                return t.name().as_string_view() == "xml";
            default:
                return false;
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto xml::token::attribute(string_view name) const noexcept -> optional<string> {
        for (auto& a : _attributes) {
            if (xml::_matches(a.name.as_string_view(), detail::xml_local(a.name.as_string_view()), a.namespace_uri, name)) {
                return a.value;
            }
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::encoding {
    expected<xml, xml::error> xml::parse(string_view text) {
        return parse(text, options());
    }

    expected<xml, xml::error> xml::parse(const io::reader& in) {
        return parse(in, options());
    }

    async::task<expected<xml, xml::error>> xml::async_parse(const io::reader& in) noexcept {
        return async_parse(in, options());
    }

    expected<void, xml::error> xml::save(string_view path) const {
        return detail::save_text(path, to_string());
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        void XmlReaderAccess::report(const XmlReaderState& s, BlockReport& r) noexcept {
            s._scanner.report(r);
        }

        auto XmlReaderAccess::last_error(const XmlReaderState& s) noexcept -> const optional<xml::error>& {
            return s.last_error();
        }

        optional<xml> XmlReaderAccess::read(XmlReaderState& s) {
            return s.read();
        }

        auto XmlReaderAccess::async_read(const tracked_ptr<XmlReaderState>& s) -> async::task<optional<xml>> {
            return s->co_read(s);
        }

        uint64_t XmlReaderAccess::node_offset(const XmlReaderState& s) noexcept {
            return s._node_offset;
        }

        void XmlReaderAccess::fail(XmlReaderState& s, xml::error e) noexcept {
            s._typed_error = std::move(e);
            s._scanner.let_go_room();   // the reader's error, its work ended: the token's blocks given back (RULES 3.6 e)
        }

        // The state of xml::writer: the core its inline writes touch, and
        // the stream, the stage of a task's write and the stream's error
        struct XmlWriterState final : XmlWriterCore {
            XmlWriterState(const io::writer& o, const xml::style& s) noexcept
            : XmlWriterCore(s.indent), sink(o) {
                out.make_counted();   // the text, the open elements, their names and the attributes in counted plain memory (TextBlock, ElementBlock; DESIGN 1418)
                if (s.declaration) {
                    out.declaration();
                }
            }

            optional<expected<void, io::error>> before_flush() noexcept {
                if (out.failure) {
                    auto& e = *out.failure;
                    return expected<void, io::error>(io::detail::fail(e.io_error() ? *e.io_error() : io::error(make_error_code(e.code()), "encode", "xml")));
                }
                if (failed) {
                    return expected<void, io::error>(io::detail::fail(*failed));
                }
                if (out.out.empty()) {
                    return expected<void, io::error>();
                }
                return nullopt;
            }

            span<const byte> pending() const noexcept {
                return span<const byte>(reinterpret_cast<const byte*>(out.out.data()), out.out.size());
            }

            // The stream failed for good: the writing stops as at a mistake
            // (the core stopped, its failure left as it is: no mistake of the
            // document's, which last_error() shows), and what was gathered is
            // let go, so that nothing more is gathered for a flush that would
            // never write it
            void stop(const io::error& e) noexcept {
                failed = e;
                out.stop();
                out.out.clear_keeping(0);
                out.let_go_levels();   // the open elements, their names and the attributes too: the work ended (RULES 3.6 e)
            }

            // One flush at a time, in order (DESIGN 879): with no task's
            // write in flight, one load of the turn's count and the flush;
            // else the turn waited for, so the text gathered since that
            // write is sent after it, and its failure answered
            expected<void, io::error> flush() {
                if (!turn.idle()) [[unlikely]] {
                    return flush_in_turn();
                }
                return send();
            }

            SGCL_NOINLINE expected<void, io::error> flush_in_turn() {
                if (!turn.enter()) {
                    turn.wait();
                }
                FlushTurn::Held held(turn);
                return send();
            }

            expected<void, io::error> send() {
                if (auto r = before_flush()) {
                    return std::move(*r);
                }
                auto w = sink.write(pending());
                out.out.clear_keeping(sgcl::config::io_buffer_size);   // the room past an io block given back (DESIGN 561 (2), 870)
                out.shrink_keeping(sgcl::config::io_buffer_size);      // and the levels', the names' and the attributes' (DESIGN 879)
                if (!w) {
                    stop(w.error());
                    return io::detail::fail(w);
                }
                return {};
            }

            // keep: the handle's word, holding the state while the task runs.
            // The turn held for the whole flush, waited for when a write of
            // an earlier task's flush is in flight (DESIGN 879)
            async::task<expected<void, io::error>> co_flush(tracked_ptr<XmlWriterCore> keep) noexcept {
                (void)keep;
                const bool first = turn.enter();
                FlushTurn::Held held(turn);
                if (!first) [[unlikely]] {
                    (void)co_await turn.acquire();
                }
                if (auto r = before_flush()) {
                    co_return std::move(*r);
                }
                // a copy the write's slice holds: the stream may write on the
                // pool, past the frame of a task let go of (io::detail::AsyncStage);
                // what was staged let go of before the write, so what is
                // written meanwhile is all a later flush finds (DESIGN 879),
                // the room past an io block given back (DESIGN 561 (2), 870)
                const slice<const byte> staged = stage.stage(pending());
                out.out.clear_keeping(sgcl::config::io_buffer_size);
                out.shrink_keeping(sgcl::config::io_buffer_size);
                auto w = co_await sink.async_write(staged);
                stage.done();
                if (!w) {
                    stop(w.error());
                    co_return io::detail::fail(w);
                }
                co_return expected<void, io::error>();
            }

            io::writer sink;
            io::detail::AsyncStage stage;   // the text a task's write is given
            optional<io::error> failed;
            FlushTurn turn;                 // one flush at a time, in order
        };
    }

    // --- the parses of a whole document: a reader's state, no handle ---

    expected<xml, xml::error> xml::parse(string_view text, const options& o) {
        detail::XmlReaderState r(detail::XmlReaderState::viewed, text, o);   // on this stack: no handle made, the text read where it lies
        uint64_t at = 0;
        return _parse_with(r, at);
    }

    expected<xml, xml::error> xml::parse(const io::reader& in, const options& o) {
        detail::XmlReaderState r(in, o);
        uint64_t at = 0;
        return _parse_with(r, at);
    }

    expected<xml, xml::error> xml::_parse_root(string_view text, const options& o, uint64_t& at) {
        detail::XmlReaderState r(detail::XmlReaderState::viewed, text, o);
        return _parse_with(r, at);
    }

    expected<xml, xml::error> xml::_parse_root(const io::reader& in, const options& o, uint64_t& at) {
        detail::XmlReaderState r(in, o);
        return _parse_with(r, at);
    }

    async::task<expected<xml, xml::error>> xml::_async_parse_root(io::reader in, options o, uint64_t& at) noexcept {
        detail::XmlReaderState r(in, o);   // in this frame
        r.make_counted();   // a task's frame: the collector destroys it (DESIGN 1418)
        xml root;
        while (auto n = co_await r.co_read({})) {
            if (n->is_element()) {
                root = std::move(*n);
                at = r._node_offset;
            }
        }
        if (r.last_error()) {
            co_return unexpected<error>(*r.last_error());
        }
        co_return root;
    }

    // --- the handles ---

    xml::reader::reader(const string& text) noexcept
    : reader(text, options()) {
    }

    xml::reader::reader(const string& text, const options& o) noexcept
    : _s(make_tracked<detail::XmlReaderState>(text, o)) {
        _s->make_counted();   // a handle's state: the collector destroys it (DESIGN 1418)
    }

    xml::reader::reader(const io::reader& in)
    : reader(in, options()) {
    }

    xml::reader::reader(const io::reader& in, const options& o)
    : _s(make_tracked<detail::XmlReaderState>(io::detail::kept(in, "encoding::xml::reader", "reader"), o)) {
        _s->make_counted();   // a handle's state: the collector destroys it (DESIGN 1418)
    }

    auto xml::reader::last_error() const -> const optional<error>& {
        return _held()->last_error();
    }

    uint64_t xml::reader::offset() const {
        return _held()->offset();
    }

    uint32_t xml::reader::depth() const {
        return _held()->depth();
    }

    auto xml::reader::next() const -> optional<token> {
        return _held()->next();
    }

    auto xml::reader::async_next() const -> async::task<optional<token>> {
        auto& s = _held();
        return s->co_next(s);
    }

    auto xml::reader::peek() const -> optional<token> {
        return _held()->peek();
    }

    auto xml::reader::async_peek() const -> async::task<optional<token>> {
        auto& s = _held();
        return s->co_peek(s);
    }

    auto xml::reader::read() const -> optional<xml> {
        return _held()->read();
    }

    auto xml::reader::async_read() const -> async::task<optional<xml>> {
        auto& s = _held();
        return s->co_read(s);
    }

    bool xml::reader::skip() const {
        return _held()->skip();
    }

    auto xml::reader::async_skip() const -> async::task<bool> {
        auto& s = _held();
        return s->co_skip(s);
    }

    xml::writer::writer(const io::writer& out, const style& s)
    : _s(make_tracked<detail::XmlWriterState>(io::detail::kept(out, "encoding::xml::writer", "writer"), s)) {
    }

    auto xml::writer::last_error() const -> const optional<error>& {
        // a stream that failed stops the writing (the core's stop()) but
        // is no mistake of the document's: the core's failure holds only
        // the mistakes
        return _core().out.failure;
    }

    auto xml::writer::flush() const -> expected<void, io::error> {
        return static_cast<detail::XmlWriterState&>(_core()).flush();
    }

    auto xml::writer::async_flush() const -> async::task<expected<void, io::error>> {
        auto& s = io::detail::held(_s, "encoding::xml::writer");
        return static_cast<detail::XmlWriterState&>(*s).co_flush(s);
    }
}
