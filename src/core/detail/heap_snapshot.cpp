//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of heap_snapshot.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/string_data.h>
#include <src/core/detail/collector.h>
#include <src/core/detail/heap_snapshot.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <typeinfo>

namespace sgcl::inline v1::detail {
    HeapSnapshot::HeapSnapshot(bool strings)
    : _strings_text(strings) {
        _string("");
        _string_name = _string("(string)");
        _cell_block_name = _string("(root_ptr cell block)");
        _weak_cell_name = _string("(weak_ptr cell)");
        _target_name = _string("target");
        _nodes.push_back({Synthetic, _string(""), 1, 0, 1, Collector::Referrer::Kind::Object, 0});
        _nodes.push_back({Synthetic, _string("(GC roots)"), 3, 0, 3, Collector::Referrer::Kind::Object, 0});
        _nodes.push_back({Synthetic, _string("(Stack roots)"), 5, 0, 0, Collector::Referrer::Kind::Object, 0});
        _nodes.push_back({Synthetic, _string("(unique_ptr objects)"), 7, 0, 0, Collector::Referrer::Kind::Object, 0});
        _nodes.push_back({Synthetic, _string("(root_ptr cells)"), 9, 0, 0, Collector::Referrer::Kind::Object, 0});
        _edges.push_back({Root, Element, 1, GcRoots});
        _edges.push_back({GcRoots, Element, 1, StackRoots});
        _edges.push_back({GcRoots, Element, 2, UniqueRoots});
        _edges.push_back({GcRoots, Element, 3, CellRoots});
    }

    void HeapSnapshot::object(const Collector::HeapObject& o) {
        using Kind = Collector::Referrer::Kind;
        auto at = uint32_t(_nodes.size());
        *_slot(o.address, true) = at;
        Node n{};
        n.kind = o.kind;
        n.element = o.element_size;
        n.id = id_of(o.address);
        n.size = o.bytes;
        if (_is_string(o)) {
            n.type = String;
            n.name = _strings_text ? _string(_text_of(o)) : _string_name;
            _nodes.push_back(n);
            return;
        }
        switch (o.kind) {
            case Kind::Buffer: n.type = Array; n.name = _type_name(o.type); break;
            case Kind::Cell: n.type = Native; n.name = _cell_block_name; break;
            case Kind::Weak: n.type = Native; n.name = _weak_cell_name; break;
            default: n.type = Object; n.name = _type_name(o.type); break;
        }
        _nodes.push_back(n);
    }

    void HeapSnapshot::edge(const void* from, size_t offset, const void* to) {
        using Kind = Collector::Referrer::Kind;
        if (from != _last_from) {
            auto at = _slot(from, false);
            if (!at || *at == None) {
                return;
            }
            _last_from = from;
            _last_index = *at;
        }
        auto target = _slot(to, false);
        if (!target || *target == None) {
            return;
        }
        auto& node = _nodes[_last_index];
        Edge e{_last_index, Property, 0, *target};
        switch (node.kind) {
            case Kind::Buffer: {
                size_t k = offset - sizeof(ArrayBase);
                size_t i = node.element ? k / node.element : 0;
                size_t r = node.element ? k % node.element : k;
                if (r == 0) {
                    e.type = Element;
                    e.name = uint32_t(i);
                } else {
                    e.name = _string("[" + std::to_string(i) + "]+" + std::to_string(r));
                }
                break;
            }
            case Kind::Cell: e.type = Element; e.name = uint32_t(offset / sizeof(void*)); break;
            case Kind::Weak: e.type = Weak; e.name = _target_name; break;
            default: e.name = _offset_name(offset); break;
        }
        ++node.edges;
        _edges.push_back(e);
    }

    void HeapSnapshot::root(const Collector::Referrer& r, const void* to) {
        auto target = _slot(to, false);
        if (!target || *target == None) {
            return;
        }
        auto t = *target;
        if (r.kind == Collector::Referrer::Kind::Stack) {
            auto name = _thread_name(r.thread);
            if (!_stack_seen.insert(uint64_t(name) << 32 | t).second) {
                return;
            }
            _edges.push_back({StackRoots, Property, name, t});
            ++_nodes[StackRoots].edges;
            return;
        }
        uint32_t group = _nodes[t].kind == Collector::Referrer::Kind::Cell ? CellRoots : UniqueRoots;
        _edges.push_back({group, Element, _nodes[group].edges, t});
        ++_nodes[group].edges;
    }

    uint32_t HeapSnapshot::_string(const std::string& s) {
        auto [at, added] = _string_index.emplace(s, uint32_t(_strings.size()));
        if (added) {
            _strings.push_back(s);
        }
        return at->second;
    }

    uint32_t HeapSnapshot::_offset_name(size_t offset) {
        size_t w = offset / sizeof(void*);
        bool kept = offset % sizeof(void*) == 0 && w < 4096;
        if (kept && w < _offset_names.size() && _offset_names[w]) {
            return _offset_names[w];
        }
        auto name = _string("+" + std::to_string(offset));
        if (kept) {
            if (_offset_names.size() <= w) {
                _offset_names.resize(w + 1, 0);
            }
            _offset_names[w] = name;
        }
        return name;
    }

    uint32_t HeapSnapshot::_thread_name(std::thread::id id) {
        auto at = _thread_names.find(id);
        if (at != _thread_names.end()) {
            return at->second;
        }
        std::ostringstream text;
        text << "thread " << id;
        auto name = _string(text.str());
        _thread_names.emplace(id, name);
        return name;
    }

    uint32_t HeapSnapshot::_type_name(const std::type_info* type) {
        if (type == _last_type) {
            return _last_type_name;
        }
        _last_type = type;
        _last_type_name = _type_name_of(type);
        return _last_type_name;
    }

    uint32_t HeapSnapshot::_type_name_of(const std::type_info* type) {
        auto at = _type_names.find(type);
        if (at != _type_names.end()) {
            return at->second;
        }
        const char* name = type->name();
        char* demangled = nullptr;
#if __has_include(<cxxabi.h>) && !defined(_MSC_VER)
        int status = 0;
        demangled = abi::__cxa_demangle(name, nullptr, nullptr, &status);
        if (demangled && status == 0) {
            name = demangled;
        }
#endif
        std::string text;
        for (const char* p = name; *p;) {
            if (std::strncmp(p, "__1::", 5) == 0) {
                p += 5;
            } else if (std::strncmp(p, "__cxx11::", 9) == 0) {
                p += 9;
            } else {
                text += *p++;
            }
        }
        std::free(demangled);
        auto index = _string(readable(text));
        _type_names.emplace(type, index);
        return index;
    }

    void HeapSnapshot::_quote(std::string& out, const std::string& s) {
        static constexpr char hex[] = "0123456789abcdef";
        out += '"';
        for (unsigned char c : s) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += char(c);
            } else if (c < 0x20) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else {
                out += char(c);
            }
        }
        out += '"';
    }

    bool HeapSnapshot::_is_string(const Collector::HeapObject& o) noexcept {
        if (o.kind == Collector::Referrer::Kind::Buffer) {
            return same_type(*o.type, typeid(StringByte[]));
        }
        return o.kind == Collector::Referrer::Kind::Object && Page::page_of(o.address)->metadata->is_string;
    }

    auto HeapSnapshot::_text_of(const Collector::HeapObject& o) -> std::string {
        auto bytes = static_cast<const unsigned char*>(o.address);
        size_t room = o.bytes;
        if (o.kind == Collector::Referrer::Kind::Buffer) {
            bytes += sizeof(ArrayBase);
            room = room > sizeof(ArrayBase) ? room - sizeof(ArrayBase) : 0;
        }
        if (room < sizeof(StringHeader)) {
            return std::string();
        }
        size_t size = reinterpret_cast<const StringHeader*>(bytes)->size;
        size = std::min(size, room - sizeof(StringHeader));
        return utf8_prefix(bytes + sizeof(StringHeader), size, TextBytes);
    }

    auto HeapSnapshot::utf8_prefix(const unsigned char* p, size_t n, size_t limit) -> std::string {
        std::string out;
        size_t i = 0;
        while (i < n) {
            unsigned char c = p[i];
            size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
            bool ok = len && i + len <= n;
            for (size_t k = 1; ok && k < len; ++k) {
                ok = (p[i + k] & 0xC0) == 0x80;
            }
            if (ok && len > 1) {   // no overlong forms, no surrogates, nothing past U+10FFFF
                uint32_t cp = len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
                for (size_t k = 1; k < len; ++k) {
                    cp = cp << 6 | (p[i + k] & 0x3F);
                }
                ok = (len == 2 && cp >= 0x80) || (len == 3 && cp >= 0x800 && (cp < 0xD800 || cp > 0xDFFF)) || (len == 4 && cp >= 0x10000 && cp <= 0x10FFFF);
            }
            size_t take = ok ? len : 1;
            size_t add = ok ? len : 3;
            if (out.size() + add > limit) {
                break;
            }
            if (ok) {
                out.append(reinterpret_cast<const char*>(p + i), len);
            } else {
                out += "\xEF\xBF\xBD";
            }
            i += take;
        }
        return out;
    }

    auto HeapSnapshot::readable(std::string name) -> std::string {
        static constexpr const char* aliases[][2] = {
            {"sgcl::basic_string<char, std::char_traits<char>>", "sgcl::string"},
            {"sgcl::basic_string<wchar_t, std::char_traits<wchar_t>>", "sgcl::wstring"},
            {"sgcl::basic_string<char8_t, std::char_traits<char8_t>>", "sgcl::u8string"},
            {"sgcl::basic_string<char16_t, std::char_traits<char16_t>>", "sgcl::u16string"},
            {"sgcl::basic_string<char32_t, std::char_traits<char32_t>>", "sgcl::u32string"},
        };
        for (auto& a : aliases) {
            for (size_t at; (at = name.find(a[0])) != std::string::npos;) {
                name.replace(at, std::strlen(a[0]), a[1]);
            }
        }
        bool array = name.size() > 3 && name.compare(name.size() - 3, 3, " []") == 0;
        std::string element = array ? name.substr(0, name.size() - 3) : name;
        auto args = [&](const char* prefix, bool drop_last) -> optional<std::string> {   // the arguments of prefix<...>
            size_t n = std::strlen(prefix);
            if (element.compare(0, n, prefix) != 0 || element.back() != '>') {
                return nullopt;
            }
            std::string inner = element.substr(n, element.size() - n - 1);
            if (drop_last) {   // a trailing argument of its own (a size, a flag)
                int depth = 0;
                for (size_t k = inner.size(); k-- > 0;) {
                    depth += inner[k] == '>' ? 1 : inner[k] == '<' ? -1 : 0;
                    if (depth == 0 && inner[k] == ',') {
                        inner.resize(k);
                        break;
                    }
                }
            }
            return _undetailed(inner);
        };
        if (array) {
            static constexpr const char* buffers[][2] = {
                {"sgcl::tracked_ptr<sgcl::detail::HashNodeBase>", "(hash table buckets)"},
                {"sgcl::tracked_ptr<sgcl::detail::OrderedHashNodeBase>", "(ordered hash table buckets)"},
                {"sgcl::detail::FrameWord", "(coroutine frame)"},
            };
            for (auto& b : buffers) {
                if (element == b[0]) {
                    return b[1];
                }
            }
            if (element.rfind("sgcl::tracked_ptr<sgcl::detail::DequeBlock<", 0) == 0) {
                return "(deque map)";
            }
        } else {
            static constexpr const char* plain[][2] = {
                {"sgcl::detail::HashNodeBase", "(hash table node)"},
                {"sgcl::detail::OrderedHashNodeBase", "(ordered hash table node)"},
                {"sgcl::detail::RbNodeBase", "(sorted tree node)"},
                {"sgcl::immutable::detail::VectorBranch", "(immutable::vector branch)"},
                {"sgcl::immutable::detail::VectorRelaxed", "(immutable::vector branch)"},
                {"sgcl::detail::CellBlock", "(root_ptr cells)"},
                {"sgcl::detail::WeakCell", "(weak_ptr cell)"},
            };
            for (auto& b : plain) {
                if (element == b[0]) {
                    return b[1];
                }
            }
            static constexpr struct {
                const char* prefix;
                const char* what;
                bool drop_last;
            } templates[] = {
                {"sgcl::detail::HashNode<", "(hash table node of ", false},
                {"sgcl::detail::OrderedHashNode<", "(ordered hash table node of ", false},
                {"sgcl::detail::RbNode<", "(sorted tree node of ", false},
                {"sgcl::detail::DequeBlock<", "(deque block of ", true},
                {"sgcl::detail::ValueNode<", "(boxed ", false},
                {"sgcl::immutable::detail::VectorLeaf<", "(immutable::vector leaf of ", true},
                {"sgcl::immutable::detail::VectorTail<", "(immutable::vector leaf of ", true},
                {"sgcl::immutable::detail::ListCell<", "(immutable::list cell of ", false},
                {"sgcl::immutable::detail::HamtNode<", "(immutable map node of ", true},
            };
            for (auto& t : templates) {
                if (auto a = args(t.prefix, t.drop_last)) {
                    return t.what + *a + ")";
                }
            }
        }
        bool internal = element.substr(0, element.find('<')).find("detail::") != std::string::npos;   // the type itself the library's own
        std::string out = _undetailed(element);
        if (internal) {
            out = "(sgcl internal " + out + ")";
        }
        return array ? out + " []" : out;
    }

    auto HeapSnapshot::_undetailed(std::string s) -> std::string {
        for (size_t at; (at = s.find("detail::")) != std::string::npos;) {
            size_t begin = at;
            while (begin > 0 && (std::isalnum((unsigned char)s[begin - 1]) || s[begin - 1] == '_' || s[begin - 1] == ':')) {
                --begin;
            }
            s.erase(begin, at + 8 - begin);
        }
        return s;
    }
}
