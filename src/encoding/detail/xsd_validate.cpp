//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A document validated against a compiled set (Part 1, 3.3.4 and 3.4.4,
// 3.11.4): one pass over its elements as events — start, text, end — from a
// tree walked with an explicit stack, from text or from a stream read a
// token at a time; the same validator for all three, so that their verdicts
// are one.
//
// What is held: a frame an open element (its declaration, type, the text of
// a simple one), the content models' matcher frames (a particle a level,
// counters for repetitions), the namespace declarations in scope, and the
// identity constraints' tables, which grow with the keys the document
// holds. Work the document could make superlinear (identity selectors
// matched at every element against every open scope, prefixes looked up
// through many declarations) is charged to a budget proportional to what
// was read.
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <src/encoding/detail/xsd_compile.h>
#include <src/encoding/detail/xsd_model.h>
#include <src/encoding/detail/xsd_types.h>

#include <sgcl/core/detail/work_budget.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        constexpr size_t MaxMessage = 512;
        constexpr size_t MaxPath = 512;   // a violation's path: its last bytes
        // The ranges of counts held where the counts split (Elem::alt of
        // every open element, and the boxes one element makes; a range two
        // words): 256 KB, whatever the work budget; past it the validation
        // stops with a violation. Real and W3C models keep one box
        constexpr size_t MaxSplitRanges = size_t(1) << 14;

        bool blank(std::string_view s) noexcept {
            for (char c : s) {
                if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return false;
            }
            return true;
        }

        std::string quoted(std::string_view s) {
            if (s.size() <= 64) return "'" + std::string(s) + "'";
            size_t n = 64;
            while (n > 0 && (uint8_t(s[n]) & 0xC0) == 0x80) --n;
            return "'" + std::string(s.substr(0, n)) + "...'";
        }

        struct Attr {
            std::string_view ns;
            std::string_view local;
            std::string_view qname;
            std::string_view value;
        };

        using KeySet = std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>>;

        // The content model's matcher at one level: a particle, its count of
        // iterations, the child taken (a sequence's, a choice's, an all's)
        struct MFrame {
            int32_t particle;
            int32_t pos;
            uint64_t count;
            uint32_t bits;   // an all's: its done children in _bits
            bool split;      // this frame's particle or one above it (in its element) may split the counts (XsdParticle::splits)
        };

        struct Elem {
            std::string ns;
            std::string local;
            std::string qname;
            uint64_t index = 1;      // among its siblings of its name
            int32_t decl = -1;
            int32_t type = -1;
            enum class Mode : uint8_t {
                strict,
                lax,      // no declaration: its children by their global ones
                skip
            } mode = Mode::strict;
            bool nil = false;
            bool started = false;    // the matcher has entered the type's particle
            bool child_elements = false;
            bool text_seen = false;  // text not white space alone
            bool text_reported = false;
            bool collect = false;    // its text is a simple value
            bool keep_text = false;  // its text is compared with a fixed value (mixed content)
            bool any_text = false;   // any text at all (white space too)
            std::string text;
            uint32_t frames = 0;     // its matcher frames start here
            // where the counts split (XsdParticle::splits) into more than
            // one count: the boxes of counts its frames may have, a range
            // [lo, hi] a frame each (2 words); empty when the frames' own
            // counts are the only ones (every other model)
            std::vector<uint64_t> alt;
            uint32_t ns_decls = 0;   // its namespace declarations start here
            uint32_t scopes = 0;     // the identity scopes it opened start here
            uint32_t selected = 0;   // the selections made at it start here
            uint32_t waits = 0;      // the fields waiting for its value start here
            uint32_t line = 0;
            uint32_t column = 0;
            // the siblings' counts by name for the paths of its children
            std::string last_child;
            uint64_t last_count = 0;
            std::unique_ptr<std::unordered_map<std::string, uint64_t, sgcl::detail::KeyedHash, std::equal_to<>>> counts;
            // key tables propagated from its descendants: (identity, table)
            std::vector<std::pair<int32_t, std::unique_ptr<KeySet>>> bindings;
        };

        struct Scope {
            int32_t identity;
            uint32_t depth;
            std::unique_ptr<KeySet> table;
            std::vector<std::pair<std::string, std::pair<uint32_t, uint32_t>>> refs;   // a keyref's tuples, where they were
        };

        struct Selection {
            uint32_t scope;
            uint32_t depth;
            uint32_t line, column;
            std::vector<std::optional<std::string>> values;
            bool bad = false;
        };

        struct Wait {
            uint32_t selection;
            uint32_t field;
            uint32_t depth;
        };

        struct IdRef {
            std::string value;
            uint32_t line, column;
            std::string path;
        };

        class Validator {
        public:
            Validator(const XsdSet& set, const validate_options& o, vector<schema_violation>& out)
            : _set(set), _s(set.s), _o(o), _out(out), _max(std::max<size_t>(o.max_violations, 1)) {
                _ctx = xsd_context(set);
                // the built-in declarations of xsi:type, nil, noNamespaceSchemaLocation
                // and schemaLocation (Part 1, 3.2.7), for identity fields (a list
                // of anyURI read as a string)
                const char* const xsi[] = {"QName", "boolean", "anyURI", "string"};
                for (size_t i = 0; i < 4; ++i) {
                    auto it = _s.global_types.find("{" + std::string(XsNamespace) + "}" + xsi[i]);
                    _xsi_types[i] = it == _s.global_types.end() ? -1 : it->second;
                }
                _ctx.scope = this;
                _ctx.work = &_value_work;
                _ctx.lookup = [](const void* scope, std::string_view prefix, std::string& ns) {
                    return const_cast<Validator*>(static_cast<const Validator*>(scope))->_lookup(prefix, ns);
                };
            }

            bool stopped() const noexcept {
                return _stopped;
            }

            uint64_t work() const noexcept {
                return _work;
            }

            void start(std::string_view ns, std::string_view local, std::string_view qname, const std::vector<Attr>& attrs, uint32_t line, uint32_t column);
            void text(std::string_view t);
            void end();
            void finish();

            // A failure of the document itself (not well-formed): the last
            void broken(const std::string& message, uint32_t line, uint32_t column) {
                _violation(message, line, column, true);
            }

        private:
            const XsdSet& _set;
            const XsdSchema& _s;
            const validate_options& _o;
            vector<schema_violation>& _out;
            size_t _max;
            bool _stopped = false;
            XsdContext _ctx;
            std::vector<Elem> _elems;
            std::vector<MFrame> _frames;
            std::vector<uint8_t> _bits;
            std::vector<std::pair<std::string, std::string>> _ns;   // (prefix, namespace) declarations in scope
            std::vector<Scope> _scopes;
            std::vector<Selection> _selections;
            std::vector<Wait> _waits;
            KeySet _ids;
            std::vector<IdRef> _idrefs;
            uint64_t _read = 0;
            uint64_t _seen = 0;   // elements started
            uint64_t _work = 0;
            uint64_t _value_work = 0;   // the values' checks' (XsdContext::work), charged after each
            bool _root_done = false;
            std::string _key;
            // an element's attributes for the identity constraints' fields: the
            // value's key made only for a field that selects it
            struct AttrKey {
                std::string_view ns;
                std::string_view local;
                std::string_view value;
                int32_t type;   // -1: no declaration (the value as a string)
            };
            std::vector<AttrKey> _attr_keys;
            int32_t _xsi_types[4] = {-1, -1, -1, -1};
            std::vector<Attr> _plain;   // an element's attributes but its namespace declarations
            std::vector<uint8_t> _present;   // which of a type's attribute uses an element has   // an element's attributes' (name key, value key), for fields

            // ---- violations

            // The open elements' path, its last MaxPath bytes ("..." in
            // front of a cut one, at a step's start where one fits): made
            // from the innermost element out, so that a deep document of
            // long names costs a violation MaxPath bytes, not its depth
            // times its names
            // One step of the path: "/name", "[n]" after it from the second
            // sibling of its name on
            static void _step(const Elem& e, std::string& out) {
                out += '/';
                out += e.qname;
                if (e.index > 1) {
                    char digits[24];
                    auto r = std::to_chars(digits, digits + sizeof digits, e.index);
                    out += '[';
                    out.append(digits, r.ptr);
                    out += ']';
                }
            }

            std::string _path() const {
                if (_elems.empty()) return "/";
                // the steps that fit, from the innermost out
                size_t total = 0, first = _elems.size();
                std::string one;
                while (first > 0) {
                    one.clear();
                    _step(_elems[first - 1], one);
                    if (total + one.size() > MaxPath - (first > 1 ? 3 : 0)) break;
                    total += one.size();
                    --first;
                }
                std::string p;
                if (first == _elems.size()) {
                    // the innermost step alone is longer: its tail
                    _step(_elems.back(), one.erase());
                    size_t from = one.size() - (MaxPath - 3);
                    while (from < one.size() && (uint8_t(one[from]) & 0xC0) == 0x80) ++from;
                    return "..." + one.substr(from);
                }
                if (first > 0) p = "...";
                p.reserve(p.size() + total);
                for (size_t i = first; i < _elems.size(); ++i) _step(_elems[i], p);
                return p;
            }

            // A violation; stop: one that ends the validation (its own
            // message the reason), kept past max_violations. The one past
            // max_violations ends it too, in its place, a violation of its
            // own saying so (RULES 5 "Nothing silent"; json_schema's form,
            // DESIGN 955 point 8, 969): max_violations kept and the stop
            void _violation(std::string message, uint32_t line, uint32_t column, std::string path, bool stop = false) {
                if (_stopped) return;
                if (!stop && _out.size() >= _max) {
                    message = "the validation stopped: " + std::to_string(_out.size() + 1) + " violations against max_violations " + std::to_string(_max);
                    stop = true;
                }
                if (message.size() > MaxMessage) {
                    size_t n = MaxMessage - 3;
                    while (n > 0 && (uint8_t(message[n]) & 0xC0) == 0x80) --n;
                    message.resize(n);
                    message += "...";
                }
                schema_violation v;
                v.line = line;
                v.column = column;
                v.path = string(path);
                v.message = string(message);
                _out.push_back(std::move(v));
                if (stop) _stopped = true;
            }

            void _violation(std::string message, uint32_t line, uint32_t column, bool stop = false) {
                _violation(std::move(message), line, column, _path(), stop);
            }

            void _here(std::string message, bool stop = false) {
                const Elem* e = _elems.empty() ? nullptr : &_elems.back();
                _violation(std::move(message), e ? e->line : 0, e ? e->column : 0, stop);
            }

            // ---- work

            bool _spend(uint64_t n) {
                _work += n;
                // what the document read so far allows: 64 steps a byte (an
                // element counts 16), never under the floor
                uint64_t allowance = (_read + 16 * _seen) * sgcl::detail::WorkBudget::PerUnit + sgcl::detail::WorkBudget::Floor;
                return _work <= allowance || _overspent();
            }

            [[gnu::noinline]] bool _overspent() {
                if (!_stopped) {
                    _here("the validation stopped: the document's values, identity constraints and namespace lookups take more work than its size allows", true);
                }
                return false;
            }

            // What the values' checks took (a union's members, patterns,
            // enumerations), charged to the budget
            void _charge_values() {
                if (_value_work) {
                    _spend(_value_work);
                    _value_work = 0;
                }
            }

            bool _lookup(std::string_view prefix, std::string& ns) {
                if (prefix == "xml") {
                    ns = XmlNamespace;
                    return true;
                }
                for (size_t i = _ns.size(); i-- > 0;) {
                    _spend(1);
                    if (_ns[i].first == prefix) {
                        ns = _ns[i].second;
                        return !(ns.empty() && !prefix.empty());
                    }
                }
                ns.clear();
                return prefix.empty();
            }

            std::string_view _type_name(int32_t t) {
                _key = xsd_type_name(_s, t);
                return _key;
            }

            int32_t _name_id(std::string_view ns, std::string_view local) {
                _key.clear();
                if (!ns.empty()) {
                    _key += '{';
                    _key += ns;
                    _key += '}';
                }
                _key += local;
                auto it = _s.names.find(std::string_view(_key));
                return it == _s.names.end() ? -1 : it->second;
            }

            int32_t _global(const XsdIndex& index, std::string_view ns, std::string_view local) {
                _key.clear();
                if (!ns.empty()) {
                    _key += '{';
                    _key += ns;
                    _key += '}';
                }
                _key += local;
                auto it = index.find(std::string_view(_key));
                return it == index.end() ? -1 : it->second;
            }

            static std::string _name(std::string_view ns, std::string_view local) {
                return ns.empty() ? std::string(local) : "{" + std::string(ns) + "}" + std::string(local);
            }

            // ---- the matcher

            struct Match {
                int32_t decl = -1;
                int32_t wildcard = -1;
            };

            // The smallest child position in [from, to] that may start with the element
            int32_t _find(const XsdParticle& q, int32_t name, std::string_view ns, int32_t from, int32_t to) const {
                if (from > to) return -1;
                int32_t best = -1;
                if (name >= 0) {
                    auto it = std::lower_bound(q.names.begin(), q.names.end(), std::make_pair(name, from));
                    if (it != q.names.end() && it->first == name && it->second <= to) best = it->second;
                }
                // the wildcards by position (the table's order): from the
                // first at `from`, up to `to` and the name's position (two
                // wildcards in one window overlap nowhere, UPA: compiled with
                // a check of every pair, which the schema's budget bounds)
                auto w = std::lower_bound(q.wildcards.begin(), q.wildcards.end(), from, [](const std::pair<int32_t, int32_t>& e, int32_t p) { return e.second < p; });
                for (; w != q.wildcards.end() && w->second <= to && (best < 0 || w->second < best); ++w) {
                    if (_s.wildcards[size_t(w->first)].allows(ns)) return w->second;
                }
                return best;
            }

            int32_t _reach(const XsdParticle& q) const {
                int32_t n = int32_t(q.children.size());
                if (n == 0) return -1;
                return q.kind == XsdParticle::Kind::sequence ? std::min<int32_t>(int32_t(q.next_required[0]), n - 1) : n - 1;
            }

            // An all's child for the element: not done (nor the one taken now)
            int32_t _find_all(const XsdParticle& q, const MFrame& f, int32_t name) const {
                if (name < 0) return -1;
                auto it = std::lower_bound(q.names.begin(), q.names.end(), std::make_pair(name, 0));
                for (; it != q.names.end() && it->first == name; ++it) {
                    int32_t j = it->second;
                    if (j != f.pos && !_bits[f.bits + uint32_t(j)]) return j;
                }
                return -1;
            }

            // Whether a particle may start with the element
            bool _starts(int32_t p, int32_t name, std::string_view ns) const {
                const XsdParticle& q = _s.particles[size_t(p)];
                if (q.max == 0) return false;
                switch (q.kind) {
                    case XsdParticle::Kind::element: {
                        if (name < 0) return false;
                        auto it = std::lower_bound(q.names.begin(), q.names.end(), std::make_pair(name, INT32_MIN));
                        return it != q.names.end() && it->first == name;
                    }
                    case XsdParticle::Kind::any: return _s.wildcards[size_t(q.wildcard)].allows(ns);
                    default: return _find(q, name, ns, 0, _reach(q)) >= 0;
                }
            }

            Match _leaf(const XsdParticle& q, int32_t name) const {
                Match m;
                if (q.kind == XsdParticle::Kind::any) {
                    m.wildcard = q.wildcard;
                } else {
                    auto it = std::lower_bound(q.names.begin(), q.names.end(), std::make_pair(name, INT32_MIN));
                    m.decl = it->second;
                }
                return m;
            }

            void _truncate(size_t keep) {
                for (size_t i = keep; i < _frames.size(); ++i) {
                    if (_s.particles[size_t(_frames[i].particle)].kind == XsdParticle::Kind::all) {
                        _bits.resize(_frames[i].bits);
                        break;
                    }
                }
                _frames.resize(keep);
            }

            // Into a particle known to start with the element, down to its
            // leaf; `split`: the frame above it (in its element) may split
            Match _descend(int32_t p, int32_t name, std::string_view ns, bool split) {
                while (true) {
                    const XsdParticle& q = _s.particles[size_t(p)];
                    split = split || q.splits;
                    MFrame f{p, -1, 1, 0, split};
                    switch (q.kind) {
                        case XsdParticle::Kind::element:
                        case XsdParticle::Kind::any:
                            _frames.push_back(f);
                            return _leaf(q, name);
                        case XsdParticle::Kind::all:
                            f.bits = uint32_t(_bits.size());
                            _bits.resize(_bits.size() + q.children.size(), 0);
                            f.pos = -1;
                            f.pos = _find_all(q, f, name);
                            break;
                        default:
                            f.pos = _find(q, name, ns, 0, _reach(q));
                            break;
                    }
                    _frames.push_back(f);
                    p = q.children[size_t(f.pos)];
                }
            }

            // What a particle may start with, for a message: a few names
            std::string _expected(int32_t p, int32_t from = 0) const {
                const XsdParticle& q = _s.particles[size_t(p)];
                std::string out;
                size_t n = 0;
                auto add = [&](const std::string& s) {
                    if (n == 4) {
                        out += ", ...";
                    } else if (n < 4) {
                        out += (n ? ", " : "") + s;
                    }
                    ++n;
                };
                if (q.kind == XsdParticle::Kind::element) {
                    for (auto& [name, decl] : q.names) add(_s.name_list[size_t(name)].key());
                } else if (q.kind == XsdParticle::Kind::any) {
                    add("an element of " + _s.wildcards[size_t(q.wildcard)].describe());
                } else {
                    int32_t to = q.kind == XsdParticle::Kind::sequence && size_t(from) < q.children.size() ? int32_t(q.next_required[size_t(from)]) : int32_t(q.children.size()) - 1;
                    for (auto& [name, pos] : q.names) {
                        if (pos >= from && pos <= to) add(_s.name_list[size_t(name)].key());
                    }
                    for (auto& [w, pos] : q.wildcards) {
                        if (pos >= from && pos <= to) add("an element of " + _s.wildcards[size_t(w)].describe());
                    }
                }
                return out.empty() ? "nothing" : out;
            }

            // The parent's content model takes the element; or the reason it does not
            bool _match(Elem& e, int32_t name, std::string_view ns, Match& m, std::string& why) {
                const XsdType& t = _s.types[size_t(e.type)];
                int32_t root = t.particle;
                if (root < 0) {
                    why = "no element is allowed in " + e.qname + " (its type has empty content)";
                    return false;
                }
                if (!e.started) {
                    if (_starts(root, name, ns)) {
                        e.started = true;
                        m = _descend(root, name, ns, false);
                        return true;
                    }
                    why = "expected " + _expected(root);
                    return false;
                }
                if (!e.alt.empty() || (_frames.size() > e.frames && _frames.back().split)) {
                    return _match_split(e, name, ns, m, why);
                }
                for (size_t i = _frames.size(); i-- > e.frames;) {
                    MFrame& f = _frames[i];
                    const XsdParticle& q = _s.particles[size_t(f.particle)];
                    int32_t n = int32_t(q.children.size());
                    switch (q.kind) {
                        case XsdParticle::Kind::element:
                        case XsdParticle::Kind::any:
                            if (f.count < q.max && _starts(f.particle, name, ns)) {
                                ++f.count;
                                _truncate(i + 1);
                                m = _leaf(q, name);
                                return true;
                            }
                            if (f.count < q.min) {
                                why = "expected " + _expected(f.particle) + " (" + std::to_string(q.min - f.count) + " more)";
                                return false;
                            }
                            break;
                        case XsdParticle::Kind::sequence: {
                            int32_t k = f.pos + 1;
                            if (k < n) {
                                int32_t hi = std::min<int32_t>(int32_t(q.next_required[size_t(k)]), n - 1);
                                int32_t pos = _find(q, name, ns, k, hi);
                                if (pos >= 0) {
                                    f.pos = pos;
                                    _truncate(i + 1);
                                    m = _descend(q.children[size_t(pos)], name, ns, f.split);
                                    return true;
                                }
                                if (int32_t(q.next_required[size_t(k)]) < n) {
                                    why = "expected " + _expected(f.particle, k);
                                    return false;
                                }
                            }
                            if (f.count < q.max) {
                                int32_t pos = _find(q, name, ns, 0, _reach(q));
                                if (pos >= 0) {
                                    ++f.count;
                                    f.pos = pos;
                                    _truncate(i + 1);
                                    m = _descend(q.children[size_t(pos)], name, ns, f.split);
                                    return true;
                                }
                            }
                            if (f.count < q.min && !q.term_nullable) {
                                why = "expected " + _expected(f.particle);
                                return false;
                            }
                            break;
                        }
                        case XsdParticle::Kind::choice:
                            if (f.count < q.max) {
                                int32_t pos = _find(q, name, ns, 0, n - 1);
                                if (pos >= 0) {
                                    ++f.count;
                                    f.pos = pos;
                                    _truncate(i + 1);
                                    m = _descend(q.children[size_t(pos)], name, ns, f.split);
                                    return true;
                                }
                            }
                            if (f.count < q.min && !q.term_nullable) {
                                why = "expected " + _expected(f.particle);
                                return false;
                            }
                            break;
                        case XsdParticle::Kind::all: {
                            int32_t pos = _find_all(q, f, name);
                            if (pos >= 0) {
                                if (f.pos >= 0) _bits[f.bits + uint32_t(f.pos)] = 1;
                                f.pos = pos;
                                _truncate(i + 1);
                                m = _descend(q.children[size_t(pos)], name, ns, f.split);
                                return true;
                            }
                            for (int32_t j = 0; j < n; ++j) {
                                if (j != f.pos && !_bits[f.bits + uint32_t(j)] && !_s.particles[size_t(q.children[size_t(j)])].nullable) {
                                    why = "expected " + _expected(q.children[size_t(j)]);
                                    return false;
                                }
                            }
                            break;
                        }
                    }
                }
                why = "no more elements are allowed here";
                return false;
            }

            // The content model at the end of its element: nothing required
            // left, by one set of the counts at least (the frames' own, or
            // one of a split's)
            bool _complete(Elem& e, std::string& why) {
                const XsdType& t = _s.types[size_t(e.type)];
                if (t.particle < 0) return true;
                if (!e.started) {
                    if (_s.particles[size_t(t.particle)].nullable) return true;
                    why = "expected " + _expected(t.particle);
                    return false;
                }
                if (e.alt.empty()) return _complete_with(e, [&](size_t i) { return _frames[i].count; }, &why);
                // a box completes when each frame's largest count does
                // (the conditions are each a frame's count at its minimum)
                size_t width = 2 * (_frames.size() - e.frames);
                for (size_t k = 0; k < e.alt.size(); k += width) {
                    if (_complete_with(e, [&](size_t i) { return e.alt[k + 2 * (i - e.frames) + 1]; }, k == 0 ? &why : nullptr)) return true;
                }
                return false;
            }

            template<class Count>
            bool _complete_with(Elem& e, const Count& count, std::string* why) {
                for (size_t i = _frames.size(); i-- > e.frames;) {
                    const MFrame& f = _frames[i];
                    const XsdParticle& q = _s.particles[size_t(f.particle)];
                    int32_t n = int32_t(q.children.size());
                    uint64_t c = count(i);
                    switch (q.kind) {
                        case XsdParticle::Kind::element:
                        case XsdParticle::Kind::any:
                            if (c < q.min) {
                                if (why) *why = "expected " + _expected(f.particle) + " (" + std::to_string(q.min - c) + " more)";
                                return false;
                            }
                            break;
                        case XsdParticle::Kind::sequence: {
                            int32_t k = f.pos + 1;
                            if (k < n && int32_t(q.next_required[size_t(k)]) < n) {
                                if (why) *why = "expected " + _expected(f.particle, k);
                                return false;
                            }
                            if (c < q.min && !q.term_nullable) {
                                if (why) *why = "expected " + _expected(f.particle);
                                return false;
                            }
                            break;
                        }
                        case XsdParticle::Kind::choice:
                            if (c < q.min && !q.term_nullable) {
                                if (why) *why = "expected " + _expected(f.particle);
                                return false;
                            }
                            break;
                        case XsdParticle::Kind::all:
                            for (int32_t j = 0; j < n; ++j) {
                                if (j != f.pos && !_bits[f.bits + uint32_t(j)] && !_s.particles[size_t(q.children[size_t(j)])].nullable) {
                                    if (why) *why = "expected " + _expected(q.children[size_t(j)]);
                                    return false;
                                }
                            }
                            break;
                    }
                }
                return true;
            }

            // ---- where the counts split (XsdParticle::splits)
            //
            // A group whose restart takes an element that a particle inside
            // it may also go on with, the same particle either way (Unique
            // Particle Attribution holds: one particle, Part 1, 3.8.6), as
            // (a{1,2}){2} on a a a: the second a ends the first iteration or
            // goes on in it. The particle each element takes is the same
            // whichever way the counts went, so the frames (particles and
            // positions) are one; what may differ is the counts. They are
            // followed as boxes: a range [lo, hi] of counts a frame, every
            // combination of them possible (Elem::alt; the frames' own
            // counts while there is one count a frame). Each element moves
            // every box by every way it is taken that leads to the frames
            // the first way leads to: the frame's range one more (the part
            // below its maximum) or the same, the frames below it new at 1.
            // Then the boxes are made few, exactly (the same documents
            // accepted):
            //  - a repetition without an upper bound holds its counts at its
            //    minimum (any more is the same to what follows);
            //  - a range is held to its smallest count at or above the least
            //    that lets the frame be left, as a smaller count allows all a
            //    larger one does (as many more repeats, the frame left as
            //    well, the same after a repeat);
            //  - a box whose counts another box allows for, frame by frame,
            //    is dropped (each box against those kept: the boxes times
            //    the boxes kept, a few);
            //  - boxes that differ in one frame's range only are joined where
            //    the ranges meet or overlap (sorted by the other frames' ranges).
            // (a+){1,100} on any number of a keeps one box of single counts,
            // so it costs the frames a way an element; the work, the boxes
            // times the frames (and the joins' sorts), is charged to the
            // validation's budget, the ranges held to MaxSplitRanges.

            // A way an element is taken: at the frame, to the position, the
            // frame's counts one more or not; the frame's counts it takes
            // (below its maximum where it repeats)
            struct Way {
                uint32_t set;
                uint32_t frame;
                int32_t pos;
                bool bump;
                uint64_t lo, hi;
            };

            std::vector<Way> _ways;
            std::vector<std::pair<int32_t, int32_t>> _path_a, _path_b;   // (particle, position) a frame of the element
            std::vector<uint64_t> _sets;    // the boxes one element makes
            std::vector<uint64_t> _own;     // the frames' own counts as a box
            std::vector<uint32_t> _order, _kept;
            std::vector<uint64_t> _leasts;   // the least count that lets each frame of _path_a be left
            size_t _split_live = 0;   // the words in Elem::alt of the open elements, held to 2 x MaxSplitRanges

            // Past MaxSplitRanges (words / 2): the validation stops (false)
            bool _split_held(size_t words) {
                return words <= 2 * MaxSplitRanges || _split_stop();
            }

            [[gnu::noinline]] bool _split_stop() {
                if (!_stopped) {
                    _here("the validation stopped: the content model's counts split into more than " + std::to_string(MaxSplitRanges) + " ranges (repetitions inside repetitions)", true);
                }
                return false;
            }

            static uint64_t _held(const XsdParticle& q, uint64_t c) noexcept {
                return q.max == XsdUnbounded ? std::min<uint64_t>(c, std::max<uint64_t>(q.min, 1)) : c;
            }

            // The least count that lets a frame be left
            static uint64_t _least(const XsdParticle& q) noexcept {
                switch (q.kind) {
                    case XsdParticle::Kind::element:
                    case XsdParticle::Kind::any: return q.min;
                    case XsdParticle::Kind::sequence:
                    case XsdParticle::Kind::choice: return q.term_nullable ? 0 : q.min;
                    default: return 0;
                }
            }

            // A frame's range held: an unbounded repetition's at its
            // minimum, the counts at or above the least to the smallest
            static void _hold(const XsdParticle& q, uint64_t& lo, uint64_t& hi) noexcept {
                lo = _held(q, lo);
                hi = _held(q, hi);
                uint64_t least = std::max(lo, _least(q));
                if (hi > least) hi = least;
            }

            // Where a walk of the ways stopped, made into words only when no
            // way takes the element: the particle that expected more (its
            // child position from which, the elements it still needs), or
            // none (-1): no more elements are allowed
            struct Stop {
                int32_t particle = -1;
                int32_t from = 0;
                uint64_t more = 0;
            };

            std::string _stop_message(const Stop& w) const {
                if (w.particle < 0) return "no more elements are allowed here";
                std::string m = "expected " + _expected(w.particle, w.from);
                if (w.more) m += " (" + std::to_string(w.more) + " more)";
                return m;
            }

            // The ways one box takes the element, innermost first, up to a
            // frame that cannot be left; where the walk stopped
            void _ways_of(Elem& e, uint32_t set, const uint64_t* box, int32_t name, std::string_view ns, Stop& why) {
                for (size_t i = _frames.size(); i-- > e.frames;) {
                    const MFrame& f = _frames[i];
                    const XsdParticle& q = _s.particles[size_t(f.particle)];
                    int32_t n = int32_t(q.children.size());
                    uint32_t at = uint32_t(i - e.frames);
                    uint64_t lo = box[2 * at], hi = box[2 * at + 1];
                    // the counts that may repeat: below the maximum (lo < max)
                    uint64_t top = lo < q.max ? std::min(hi, q.max - 1) : 0;
                    switch (q.kind) {
                        case XsdParticle::Kind::element:
                        case XsdParticle::Kind::any:
                            if (lo < q.max && _starts(f.particle, name, ns)) _ways.push_back(Way{set, at, -1, true, lo, top});
                            if (hi < q.min) {
                                why = Stop{f.particle, 0, q.min - hi};
                                return;
                            }
                            break;
                        case XsdParticle::Kind::sequence: {
                            int32_t k = f.pos + 1;
                            if (k < n) {
                                int32_t to = std::min<int32_t>(int32_t(q.next_required[size_t(k)]), n - 1);
                                int32_t pos = _find(q, name, ns, k, to);
                                if (pos >= 0) _ways.push_back(Way{set, at, pos, false, lo, hi});
                                if (int32_t(q.next_required[size_t(k)]) < n) {
                                    why = Stop{f.particle, k, 0};
                                    return;
                                }
                            }
                            if (lo < q.max) {
                                int32_t pos = _find(q, name, ns, 0, _reach(q));
                                if (pos >= 0) _ways.push_back(Way{set, at, pos, true, lo, top});
                            }
                            if (hi < q.min && !q.term_nullable) {
                                why = Stop{f.particle, 0, 0};
                                return;
                            }
                            break;
                        }
                        case XsdParticle::Kind::choice:
                            if (lo < q.max) {
                                int32_t pos = _find(q, name, ns, 0, n - 1);
                                if (pos >= 0) _ways.push_back(Way{set, at, pos, true, lo, top});
                            }
                            if (hi < q.min && !q.term_nullable) {
                                why = Stop{f.particle, 0, 0};
                                return;
                            }
                            break;
                        case XsdParticle::Kind::all:
                            // never split: xs:all is a content model's top, its
                            // children elements (a way past it is the frames')
                            why = Stop{};
                            return;
                    }
                }
                why = Stop{};
            }

            // The frames a way leads to: the element's frames above it, its
            // own at the new position, the descent below
            bool _path_of(const Elem& e, const Way& w, int32_t name, std::string_view ns, std::vector<std::pair<int32_t, int32_t>>& out) {
                out.clear();
                for (uint32_t j = 0; j < w.frame; ++j) out.emplace_back(_frames[e.frames + j].particle, _frames[e.frames + j].pos);
                int32_t p = _frames[e.frames + w.frame].particle;
                out.emplace_back(p, w.pos);
                if (w.pos < 0) return true;
                p = _s.particles[size_t(p)].children[size_t(w.pos)];
                while (true) {
                    const XsdParticle& q = _s.particles[size_t(p)];
                    if (q.kind == XsdParticle::Kind::element || q.kind == XsdParticle::Kind::any) {
                        out.emplace_back(p, -1);
                        return true;
                    }
                    if (q.kind == XsdParticle::Kind::all) return false;
                    int32_t pos = _find(q, name, ns, 0, _reach(q));
                    if (pos < 0) return false;
                    out.emplace_back(p, pos);
                    p = q.children[size_t(pos)];
                }
            }

            const uint64_t* _box(uint32_t k, size_t to) const noexcept {
                return _sets.data() + size_t(k) * 2 * to;
            }

            // Whether box a allows for every count of box b, frame by frame:
            // b's counts up to a's smallest count at or above the least are
            // a's (a larger count of b is allowed for by that one)
            bool _covers(const uint64_t* a, const uint64_t* b, size_t to) const noexcept {
                for (size_t j = 0; j < to; ++j) {
                    uint64_t alo = a[2 * j], ahi = a[2 * j + 1], blo = b[2 * j], bhi = b[2 * j + 1];
                    uint64_t least = _leasts[j];
                    uint64_t top = ahi >= least ? std::min(bhi, std::max(alo, least)) : bhi;
                    if (blo <= top && (blo < alo || top > ahi)) return false;
                }
                return true;
            }

            // The boxes in _order that no other in it covers (_order kept):
            // each against those kept so far, a box kept until one later
            // covers it (a cover of a cover covers: a box dropped is covered
            // by one kept in the end; of two equal boxes the first is kept)
            bool _drop_covered(size_t to) {
                if (_order.size() < 2) return true;
                _kept.clear();
                for (uint32_t b : _order) {
                    if (!_spend(2 * (_kept.size() + 1) * to)) return false;
                    bool covered = false;
                    for (uint32_t k : _kept) {
                        if (_covers(_box(k, to), _box(b, to), to)) {
                            covered = true;
                            break;
                        }
                    }
                    if (covered) continue;
                    _kept.erase(std::remove_if(_kept.begin(), _kept.end(), [&](uint32_t k) { return _covers(_box(b, to), _box(k, to), to); }), _kept.end());
                    _kept.push_back(b);
                }
                _order.swap(_kept);
                return true;
            }

            // The boxes that differ in frame d's range only, joined where the
            // ranges meet or overlap (sorted by the other ranges, then d's)
            bool _join(size_t to, size_t d) {
                size_t n = _order.size();
                if (n < 2) return true;
                size_t width = 2 * to;
                if (!_spend(uint64_t(n) * width * uint64_t(std::bit_width(n)))) return false;
                auto same = [&](uint32_t a, uint32_t b) {
                    const uint64_t *x = _box(a, to), *y = _box(b, to);
                    for (size_t w = 0; w < width; ++w) {
                        if (w / 2 != d && x[w] != y[w]) return false;
                    }
                    return true;
                };
                std::sort(_order.begin(), _order.end(), [&](uint32_t a, uint32_t b) {
                    const uint64_t *x = _box(a, to), *y = _box(b, to);
                    for (size_t w = 0; w < width; ++w) {
                        if (w / 2 != d && x[w] != y[w]) return x[w] < y[w];
                    }
                    return x[2 * d] < y[2 * d];
                });
                const XsdParticle& q = _s.particles[size_t(_path_a[d].first)];
                _kept.clear();
                for (uint32_t k : _order) {
                    if (!_kept.empty() && same(_kept.back(), k)) {
                        uint64_t* cur = _sets.data() + size_t(_kept.back()) * width + 2 * d;
                        const uint64_t* next = _box(k, to) + 2 * d;
                        if (next[0] - 1 <= cur[1]) {   // counts are at least 1
                            cur[1] = std::max(cur[1], next[1]);
                            _hold(q, cur[0], cur[1]);
                            continue;
                        }
                    }
                    _kept.push_back(k);
                }
                _order.swap(_kept);
                return true;
            }

            // The last element a single set of counts took to a single set:
            // the element's frames before, its name, and what followed (the
            // frames after, the match, the work). The matcher is a function
            // of the frames and the name, so the same again takes the same
            // way at the same charge: a run of a in (a+){1,100} pays the
            // ways once (frames of an xs:all, whose state is outside the
            // frames, and names without a declaration are never kept)
            struct Memo {
                bool valid = false;
                int32_t name = -1;
                std::vector<MFrame> before, after;
                Match m;
                uint64_t work = 0;
            } _memo;

            static bool _same(const MFrame& a, const MFrame& b) noexcept {
                return a.particle == b.particle && a.pos == b.pos && a.count == b.count && a.split == b.split;
            }

            // No frame from `from` on is an xs:all's
            bool _memo_holds(size_t from) const noexcept {
                for (size_t i = from; i < _frames.size(); ++i) {
                    if (_s.particles[size_t(_frames[i].particle)].kind == XsdParticle::Kind::all) return false;
                }
                return true;
            }

            bool _match_split(Elem& e, int32_t name, std::string_view ns, Match& m, std::string& why) {
                size_t length = _frames.size() - e.frames;
                bool point = e.alt.empty() && name >= 0;
                if (point && _memo.valid && _memo.name == name && _memo.before.size() == length &&
                    std::equal(_memo.before.begin(), _memo.before.end(), _frames.begin() + ptrdiff_t(e.frames), _same)) {
                    if (!_spend(_memo.work)) return false;
                    _frames.resize(e.frames);
                    _frames.insert(_frames.end(), _memo.after.begin(), _memo.after.end());
                    m = _memo.m;
                    return true;
                }
                point = point && _memo_holds(e.frames);
                if (point) _memo.before.assign(_frames.begin() + ptrdiff_t(e.frames), _frames.end());
                _memo.valid = false;
                uint64_t work = _work;
                if (!_match_ways(e, name, ns, m, why)) return false;
                if (point && e.alt.empty() && _memo_holds(e.frames)) {
                    _memo.after.assign(_frames.begin() + ptrdiff_t(e.frames), _frames.end());
                    _memo.name = name;
                    _memo.m = m;
                    _memo.work = _work - work;
                    _memo.valid = true;
                }
                return true;
            }

            bool _match_ways(Elem& e, int32_t name, std::string_view ns, Match& m, std::string& why) {
                size_t length = _frames.size() - e.frames;
                const uint64_t* boxes = e.alt.data();
                size_t sets = e.alt.size() / (2 * length);
                if (e.alt.empty()) {
                    _own.resize(2 * length);
                    for (size_t j = 0; j < length; ++j) _own[2 * j] = _own[2 * j + 1] = _frames[e.frames + j].count;
                    boxes = _own.data();
                    sets = 1;
                }
                if (!_spend(sets * length)) return false;
                _ways.clear();
                Stop stop, other;
                for (size_t k = 0; k < sets; ++k) _ways_of(e, uint32_t(k), boxes + k * 2 * length, name, ns, k == 0 ? stop : other);
                if (_ways.empty()) {
                    why = _stop_message(stop);
                    return false;
                }
                // the frames of the first way; the boxes of every way that
                // leads to the same frames
                const Way first = _ways[0];
                if (!_path_of(e, first, name, ns, _path_a)) {
                    why = _stop_message(stop);
                    return false;
                }
                size_t to = _path_a.size();
                _leasts.resize(to);
                for (size_t j = 0; j < to; ++j) _leasts[j] = _least(_s.particles[size_t(_path_a[j].first)]);
                _sets.clear();
                for (size_t i = 0; i < _ways.size(); ++i) {
                    const Way& w = _ways[i];
                    if (!_spend(to)) return false;
                    if (!_split_held(_sets.size() + 2 * to)) return false;
                    size_t at = _sets.size();
                    const uint64_t* box = boxes + size_t(w.set) * 2 * length;
                    for (uint32_t j = 0; j < to; ++j) {
                        uint64_t lo = 1, hi = 1;
                        if (j < w.frame) {
                            lo = box[2 * j];
                            hi = box[2 * j + 1];
                        } else if (j == w.frame) {
                            lo = w.lo + (w.bump ? 1 : 0);
                            hi = w.hi + (w.bump ? 1 : 0);
                        }
                        _hold(_s.particles[size_t(_path_a[j].first)], lo, hi);
                        _sets.push_back(lo);
                        _sets.push_back(hi);
                    }
                    if (i == 0) continue;
                    // a box the first way's allows for adds nothing, whatever
                    // frames its way leads to; else only one to the same frames
                    if (_covers(_sets.data(), _sets.data() + at, to) || !_path_of(e, w, name, ns, _path_b) || _path_b != _path_a) _sets.resize(at);
                }
                // made few: covered boxes dropped, then boxes joined frame by
                // frame, then covered ones again
                size_t count = _sets.size() / (2 * to);
                _order.resize(count);
                for (uint32_t k = 0; k < count; ++k) _order[k] = k;
                if (!_drop_covered(to)) return false;
                if (_order.size() > 1) {
                    size_t before = _order.size();
                    for (size_t d = 0; d < to && _order.size() > 1; ++d) {
                        if (!_join(to, d)) return false;
                    }
                    if (_order.size() < before && !_drop_covered(to)) return false;
                }
                _split_live -= e.alt.size();
                bool single = _order.size() == 1;
                for (uint32_t j = 0; single && j < to; ++j) single = _box(_order[0], to)[2 * j] == _box(_order[0], to)[2 * j + 1];
                if (!_split_held(_split_live + (single ? 0 : _order.size() * 2 * to))) {
                    _split_live += e.alt.size();
                    return false;
                }
                // the frames moved the first way's; their counts the first
                // box's lows, the boxes kept where there is more than one count
                size_t keep = e.frames + first.frame;
                _frames[keep].pos = first.pos;
                bool split = _frames[keep].split;
                _truncate(keep + 1);
                if (first.pos < 0) {
                    m = _leaf(_s.particles[size_t(_frames[keep].particle)], name);
                } else {
                    m = _descend(_s.particles[size_t(_frames[keep].particle)].children[size_t(first.pos)], name, ns, split);
                }
                for (size_t j = 0; j < to; ++j) _frames[e.frames + j].count = _box(_order[0], to)[2 * j];
                e.alt.clear();
                if (!single) {
                    for (uint32_t k : _order) e.alt.insert(e.alt.end(), _box(k, to), _box(k, to) + ptrdiff_t(2 * to));
                }
                _split_live += e.alt.size();
                return true;
            }

            // ---- values

            // A simple value: its key, or a violation (false); what it is of
            // made into words only for a violation
            template<class What>
            bool _value(int32_t type, std::string_view text, XsdValue& v, const What& what) {
                std::string e = xsd_validate(_s, type, text, _ctx, v);
                _charge_values();
                if (!e.empty()) {
                    _here(what() + ": " + e);
                    return false;
                }
                return true;
            }

            void _ids_of(int32_t type, const XsdValue& v) {
                const XsdType& t = _s.types[size_t(type)];
                if (t.special == XsdSpecial::none) return;
                auto one = [&](const XsdValue& x) {
                    if (t.special == XsdSpecial::id) {
                        if (!_ids.insert(x.text).second) _here("the ID " + quoted(x.text) + " is not unique");
                    } else if (t.special == XsdSpecial::idref) {
                        if (!_ids.count(x.text)) {
                            const Elem* e = _elems.empty() ? nullptr : &_elems.back();
                            _idrefs.push_back(IdRef{x.text, e ? e->line : 0, e ? e->column : 0, _path()});
                        }
                    } else {
                        _here(quoted(x.text) + " names no unparsed entity (there is no DTD)");
                    }
                };
                if (v.list) {
                    for (auto& x : v.items) one(x);
                } else {
                    one(v);
                }
            }

            // ---- attributes

            void _attributes(Elem& e, const std::vector<Attr>& attrs) {
                const XsdType& t = _s.types[size_t(e.type)];
                _attr_keys.clear();
                std::vector<uint8_t>& present = _present;   // reused: no allocation an element
                present.assign(t.simple ? 0 : t.attributes.size(), 0);
                uint32_t wild_ids = 0;   // attributes a wildcard took whose type is ID (Part 1, 3.4.4 clause 5)
                for (const Attr& a : attrs) {
                    if (a.ns == XsiNamespace) {
                        int k = a.local == "type" ? 0 : a.local == "nil" ? 1 : a.local == "noNamespaceSchemaLocation" ? 2 : a.local == "schemaLocation" ? 3 : -1;
                        if (k >= 0) {
                            // an attribute as any other to a field's @* (W3C idL100)
                            if (!_scopes.empty()) _attr_keys.push_back(AttrKey{a.ns, a.local, a.value, _xsi_types[k]});
                            continue;
                        }
                    }
                    auto what = [&] { return "the attribute " + std::string(a.qname) + " of " + e.qname; };
                    int32_t decl = -1;
                    bool fixed = false;
                    const XsdValue* fixed_value = nullptr;
                    if (e.mode == Elem::Mode::lax || t.simple) {
                        if (t.simple && e.mode != Elem::Mode::lax) {
                             _here(what() + " is not allowed (the type " + std::string(_type_name(e.type)) + " is simple)");
                            continue;
                        }
                        decl = _global(_s.global_attributes, a.ns, a.local);
                    } else {
                        int32_t id = _name_id(a.ns, a.local);
                        auto it = id < 0 ? t.attributes.end() : std::lower_bound(t.attributes.begin(), t.attributes.end(), id, [&](const XsdAttributeUse& u, int32_t n) {
                            return _s.attributes[size_t(u.attribute)].name_id < n;
                        });
                        if (it != t.attributes.end() && _s.attributes[size_t(it->attribute)].name_id == id) {
                            decl = it->attribute;
                            present[size_t(it - t.attributes.begin())] = 1;
                            fixed = it->fixed;
                            fixed_value = it->fixed_value >= 0 ? &_s.values[size_t(it->fixed_value)] : nullptr;
                        } else if (t.attribute_wildcard >= 0 && _s.wildcards[size_t(t.attribute_wildcard)].allows(a.ns)) {
                            const XsdWildcard& w = _s.wildcards[size_t(t.attribute_wildcard)];
                            if (w.process != XsdWildcard::Process::skip) {
                                decl = _global(_s.global_attributes, a.ns, a.local);
                                if (decl < 0 && w.process == XsdWildcard::Process::strict) {
                                    _here(what() + " has no declaration (the wildcard is strict)");
                                    continue;
                                }
                                if (decl >= 0 && _s.types[size_t(_s.attributes[size_t(decl)].type)].special == XsdSpecial::id &&
                                    _s.types[size_t(_s.attributes[size_t(decl)].type)].variety == XsdVariety::atomic) {
                                    ++wild_ids;
                                }
                            }
                        } else {
                            _here(what() + " is not allowed");
                            continue;
                        }
                    }
                    if (decl < 0) {
                        _attr_keys.push_back(AttrKey{a.ns, a.local, a.value, -1});
                        continue;
                    }
                    const XsdAttribute& ad = _s.attributes[size_t(decl)];
                    if (!fixed && ad.fixed) {
                        fixed = true;
                        fixed_value = ad.fixed_value >= 0 ? &_s.values[size_t(ad.fixed_value)] : nullptr;
                    }
                    XsdValue v;
                    if (!_value(ad.type, a.value, v, what)) continue;
                    if (fixed && fixed_value && xsd_compare(v, *fixed_value) != 0) {
                        _here(what() + " is " + quoted(a.value) + ", not its fixed value");
                    }
                    _ids_of(ad.type, v);
                    _attr_keys.push_back(AttrKey{a.ns, a.local, a.value, ad.type});
                }
                if (wild_ids) {
                    // Part 1, 3.4.4 clause 5: one ID a wildcard took at most,
                    // and none beside an attribute use of type ID
                    bool use_id = false;
                    for (const XsdAttributeUse& u : t.attributes) {
                        const XsdType& ut = _s.types[size_t(_s.attributes[size_t(u.attribute)].type)];
                        use_id = use_id || (ut.special == XsdSpecial::id && ut.variety == XsdVariety::atomic);
                    }
                    if (wild_ids > 1) {
                        _here("the element " + e.qname + " has more than one attribute of type ID from its attribute wildcard");
                    } else if (use_id) {
                        _here("the element " + e.qname + " has an attribute of type ID from its attribute wildcard beside one its type declares");
                    }
                }
                if (!t.simple && e.mode != Elem::Mode::lax) {
                    for (size_t i = 0; i < t.attributes.size(); ++i) {
                        if (present[i]) continue;
                        const XsdAttributeUse& u = t.attributes[i];
                        const XsdAttribute& ad = _s.attributes[size_t(u.attribute)];
                        if (u.required) {
                            _here("the required attribute " + ad.name.key() + " of " + e.qname + " is missing");
                        } else if (u.value >= 0) {
                            // a default is an attribute of the element (Part 1,
                            // 3.4.5): its IDREFs are looked up (W3C idZ012)
                            if (_s.types[size_t(ad.type)].special != XsdSpecial::none) {
                                XsdValue v;
                                if (_value(ad.type, _s.texts[size_t(u.value)], v, [&] { return "the default of the attribute " + ad.name.key() + " of " + e.qname; })) {
                                    _ids_of(ad.type, v);
                                }
                            }
                            if (!_scopes.empty()) _attr_keys.push_back(AttrKey{ad.name.ns, ad.name.local, _s.texts[size_t(u.value)], ad.type});
                        }
                    }
                }
            }

            // ---- identity constraints

            bool _step(const XsdPathStep& st, const Elem& e) const {
                switch (st.kind) {
                    case XsdPathStep::Kind::self: return true;
                    case XsdPathStep::Kind::any: return true;
                    case XsdPathStep::Kind::ns_any: return e.ns == st.ns;
                    case XsdPathStep::Kind::name: return e.local == st.local && e.ns == st.ns;
                }
                return false;
            }

            // Whether the path leads from the element at `from` (a depth) to the
            // element at `to`
            bool _path_to(const XsdPath& p, size_t from, size_t to) {
                size_t len = to - from;
                if (p.steps.size() > len || (!p.descendant && p.steps.size() != len)) return false;
                if (!_spend(p.steps.size() + 1)) return false;
                size_t at = to - p.steps.size() + 1;
                for (size_t k = 0; k < p.steps.size(); ++k) {
                    if (!_step(p.steps[k], _elems[at + k])) return false;
                }
                return true;
            }

            void _identities_start(Elem& e) {
                size_t depth = _elems.size() - 1;
                if (e.decl >= 0) {
                    for (int32_t id : _s.elements[size_t(e.decl)].identities) {
                        Scope s;
                        s.identity = id;
                        s.depth = uint32_t(depth);
                        s.table = std::make_unique<KeySet>();
                        _scopes.push_back(std::move(s));
                    }
                }
                if (_scopes.empty()) return;
                // the selectors of every scope open: this element chosen?
                for (size_t si = 0; si < _scopes.size(); ++si) {
                    const XsdIdentity& id = _s.identities[size_t(_scopes[si].identity)];
                    for (auto& p : id.selector) {
                        if (_path_to(p, _scopes[si].depth, depth)) {
                            Selection sel;
                            sel.scope = uint32_t(si);
                            sel.depth = uint32_t(depth);
                            sel.line = e.line;
                            sel.column = e.column;
                            sel.values.resize(id.fields.size());
                            _selections.push_back(std::move(sel));
                            break;
                        }
                    }
                }
                // the fields of every selection open: this element, or its attribute?
                for (size_t k = 0; k < _selections.size(); ++k) {
                    Selection& sel = _selections[k];
                    const XsdIdentity& id = _s.identities[size_t(_scopes[sel.scope].identity)];
                    for (size_t f = 0; f < id.fields.size(); ++f) {
                        for (auto& p : id.fields[f]) {
                            if (!_path_to(p, sel.depth, depth)) continue;
                            if (p.attribute) {
                                for (auto& ak : _attr_keys) {
                                    const XsdPathStep& st = p.attr;
                                    std::string_view ns = ak.ns, local = ak.local;
                                    bool ok = st.kind == XsdPathStep::Kind::any || (st.kind == XsdPathStep::Kind::ns_any && ns == st.ns) ||
                                              (st.kind == XsdPathStep::Kind::name && ns == st.ns && local == st.local);
                                    if (!ok) continue;
                                    if (sel.values[f]) {
                                        sel.bad = true;
                                        _here("a field of " + id.name.key() + " selects more than one attribute");
                                    } else if (ak.type < 0) {
                                        // Part 1, 3.11.4 clause 3: the node a field
                                        // selects has a simple type; an attribute a
                                        // wildcard skipped (or no declaration
                                        // took) has none (W3C idZ015)
                                        sel.bad = true;
                                        _here("a field of " + id.name.key() + " selects the attribute " + std::string(ak.local) + ", which has no type");
                                    } else {
                                        XsdValue v;
                                        bool refused = !xsd_validate(_s, ak.type, ak.value, _ctx, v).empty();
                                        _charge_values();
                                        if (refused) {
                                            sel.values[f] = "a" + std::string(ak.value);
                                        } else {
                                            sel.values[f] = v.key();
                                        }
                                    }
                                }
                            } else {
                                if (!e.collect && e.mode != Elem::Mode::skip) {
                                    _here("a field of " + id.name.key() + " selects " + e.qname + ", which has no simple content");
                                    sel.bad = true;
                                    continue;
                                }
                                _waits.push_back(Wait{uint32_t(k), uint32_t(f), uint32_t(depth)});
                            }
                            break;
                        }
                    }
                }
            }

            // The tables a keyref looks in: its key's at this element and those
            // its descendants passed up
            KeySet* _binding(Elem& e, int32_t identity, size_t first_scope) {
                for (size_t i = first_scope; i < _scopes.size(); ++i) {
                    if (_scopes[i].identity == identity) return _scopes[i].table.get();
                }
                for (auto& [id, table] : e.bindings) {
                    if (id == identity) return table.get();
                }
                return nullptr;
            }

            void _pass_up(Elem& parent, int32_t identity, std::unique_ptr<KeySet> table) {
                for (auto& [id, mine] : parent.bindings) {
                    if (id != identity) continue;
                    if (mine->size() < table->size()) std::swap(mine, table);
                    for (auto& k : *table) mine->insert(k);
                    return;
                }
                parent.bindings.emplace_back(identity, std::move(table));
            }

            void _identities_end(Elem& e, const std::optional<std::string>& value) {
                size_t depth = _elems.size() - 1;
                // the fields waiting for this element's value
                while (_waits.size() > e.waits) {
                    Wait w = _waits.back();
                    _waits.pop_back();
                    Selection& sel = _selections[w.selection];
                    const XsdIdentity& id = _s.identities[size_t(_scopes[sel.scope].identity)];
                    if (!value) {
                        if (e.nil && id.kind == XsdIdentity::Kind::key) {
                            _here("a field of the key " + id.name.key() + " is nil");
                            sel.bad = true;
                        }
                        continue;
                    }
                    if (sel.values[w.field]) {
                        sel.bad = true;
                        _here("a field of " + id.name.key() + " selects more than one element");
                    } else {
                        sel.values[w.field] = value;
                    }
                }
                // the selections made at this element: complete
                while (_selections.size() > e.selected) {
                    Selection sel = std::move(_selections.back());
                    _selections.pop_back();
                    Scope& sc = _scopes[sel.scope];
                    const XsdIdentity& id = _s.identities[size_t(sc.identity)];
                    if (sel.bad) continue;
                    std::string tuple;
                    bool missing = false;
                    for (auto& v : sel.values) {
                        if (!v) {
                            missing = true;
                            break;
                        }
                        tuple += std::to_string(v->size());
                        tuple += ':';
                        tuple += *v;
                    }
                    if (missing) {
                        if (id.kind == XsdIdentity::Kind::key) {
                            _violation("the key " + id.name.key() + " has a field of no value at " + e.qname, sel.line, sel.column);
                        }
                        continue;
                    }
                    if (id.kind == XsdIdentity::Kind::keyref) {
                        sc.refs.emplace_back(std::move(tuple), std::make_pair(sel.line, sel.column));
                    } else if (!sc.table->insert(std::move(tuple)).second) {
                        _violation(std::string(id.kind == XsdIdentity::Kind::key ? "the key " : "the unique constraint ") + id.name.key() + " has a duplicate value at " + e.qname,
                                   sel.line, sel.column);
                    }
                }
                // the scopes this element opened: keyrefs checked, keys passed up
                if (_scopes.size() > e.scopes) {
                    for (size_t i = e.scopes; i < _scopes.size(); ++i) {
                        Scope& sc = _scopes[i];
                        const XsdIdentity& id = _s.identities[size_t(sc.identity)];
                        if (id.kind != XsdIdentity::Kind::keyref) continue;
                        KeySet* table = _binding(e, id.refer, e.scopes);
                        for (auto& [tuple, where] : sc.refs) {
                            if (!table || !table->count(tuple)) {
                                _violation("the keyref " + id.name.key() + " refers to a value its key " + _s.identities[size_t(id.refer)].name.key() + " does not have",
                                           where.first, where.second);
                            }
                        }
                    }
                    if (depth > 0) {
                        Elem& parent = _elems[depth - 1];
                        for (size_t i = e.scopes; i < _scopes.size(); ++i) {
                            if (_s.identities[size_t(_scopes[i].identity)].kind != XsdIdentity::Kind::keyref) _pass_up(parent, _scopes[i].identity, std::move(_scopes[i].table));
                        }
                    }
                    _scopes.resize(e.scopes);
                }
                if (depth > 0) {
                    for (auto& [id, table] : e.bindings) _pass_up(_elems[depth - 1], id, std::move(table));
                }
            }

            // ---- an element assessed against its declaration (Part 1, 3.3.4)

            void _assess(Elem& e, const std::vector<Attr>& attrs) {
                const XsdElement* d = e.decl >= 0 ? &_s.elements[size_t(e.decl)] : nullptr;
                std::optional<std::string_view> xsi_type, xsi_nil;
                for (const Attr& a : attrs) {
                    if (a.ns != XsiNamespace) continue;
                    if (a.local == "type") xsi_type = a.value;
                    if (a.local == "nil") xsi_nil = a.value;
                }
                if (d && d->abstract) _here("the element " + e.qname + " is abstract");
                if (xsi_type) {
                    XsdValue q;
                    std::string err = xsd_parse_primitive(XsdPrim::qname, xsd_white_space(*xsi_type, XsdWs::collapse), _ctx, q);
                    int32_t t = err.empty() ? _global(_s.global_types, q.ns, q.local) : -1;
                    if (t < 0) {
                        _here("xsi:type " + quoted(*xsi_type) + " of " + e.qname + " names no type of the schema");
                    } else if (e.type >= 0) {
                        uint8_t blocked = uint8_t(((d ? d->block : 0) | _s.types[size_t(e.type)].block) & (DeriveExtension | DeriveRestriction));
                        if (!_derived(t, e.type, blocked)) {
                            _here("xsi:type " + quoted(*xsi_type) + " of " + e.qname + " is not derived from " + std::string(_type_name(e.type)) + " (or by a blocked method)");
                        } else {
                            e.type = t;
                        }
                    } else {
                        e.type = t;
                        e.mode = Elem::Mode::strict;
                    }
                }
                if (e.type < 0) {
                    e.type = _s.any_type;
                    e.mode = Elem::Mode::lax;
                }
                const XsdType& t = _s.types[size_t(e.type)];
                if (t.abstract) _here("the type " + std::string(_type_name(e.type)) + " of " + e.qname + " is abstract");
                if (xsi_nil) {
                    std::string_view v = xsd_white_space(*xsi_nil, XsdWs::collapse) == "true" || xsd_white_space(*xsi_nil, XsdWs::collapse) == "1" ? "true" : "";
                    bool is_bool = !v.empty() || xsd_white_space(*xsi_nil, XsdWs::collapse) == "false" || xsd_white_space(*xsi_nil, XsdWs::collapse) == "0";
                    if (!is_bool) {
                        _here("xsi:nil " + quoted(*xsi_nil) + " is not a boolean");
                    } else if (!d || !d->nillable) {
                        _here("xsi:nil on " + e.qname + ", which is not nillable");
                    } else if (!v.empty()) {
                        e.nil = true;
                        if (d->fixed) _here("xsi:nil on " + e.qname + ", which has a fixed value");
                    }
                }
                e.collect = t.simple || t.content == XsdContent::simple;
                e.keep_text = !e.collect && t.content == XsdContent::mixed && d && d->fixed;
                _attributes(e, attrs);
            }

            // Type Derivation OK (Complex/Simple) (Part 1, 3.4.6, 3.14.6):
            // every step from d up to t by a method not blocked, the steps
            // to the ur-type too (a type that is not anyType itself is
            // derived from it by restriction somewhere: block="restriction"
            // on an element of anyType refuses it)
            bool _derived(int32_t d, int32_t t, uint8_t blocked) {
                if (d == t) return true;
                uint8_t methods = 0;
                int32_t cur = d;
                for (uint32_t steps = 0; cur != t && cur >= 0 && cur != _s.any_type && steps < 1024; ++steps) {
                    uint8_t m = _s.types[size_t(cur)].derivation;
                    methods |= (m & (DeriveExtension | DeriveRestriction)) | ((m & (DeriveList | DeriveUnion)) ? DeriveRestriction : 0);
                    cur = _s.types[size_t(cur)].base;
                }
                if (cur == t) return !(methods & blocked);
                // a member of a union (its unions without facets opened at
                // compile, XsdType::flat), each charged to the budget
                const XsdType& tt = _s.types[size_t(t)];
                if (tt.simple && tt.variety == XsdVariety::union_) {
                    for (int32_t m : _s.unions[size_t(tt.flat)]) {
                        if (!_spend(1)) return false;
                        // rules-lint: ok two levels: the call is made for a member that is no union, whose own call reaches no union branch
                        if (_s.types[size_t(m)].variety != XsdVariety::union_ && m != t && _derived(d, m, blocked)) return true;
                    }
                }
                return false;
            }
        };

        void Validator::start(std::string_view ns, std::string_view local, std::string_view qname, const std::vector<Attr>& attrs, uint32_t line, uint32_t column) {
            if (_stopped) return;
            ++_seen;
            for (const Attr& a : attrs) _read += a.value.size();
            if (_elems.size() >= _o.max_depth) {
                _violation("elements nested deeper than " + std::to_string(_o.max_depth) + " (validate_options::max_depth)", line, column, true);
                return;
            }
            // the element made in place (an Elem is large: a move of one costs)
            size_t depth = _elems.size();
            _elems.emplace_back();
            Elem* parent = depth > 0 ? &_elems[depth - 1] : nullptr;
            Elem& e = _elems.back();
            e.ns.assign(ns);
            e.local.assign(local);
            e.qname.assign(qname);
            e.line = line;
            e.column = column;
            if (parent) {
                parent->child_elements = true;
                if (parent->last_child == qname) {
                    e.index = ++parent->last_count;
                } else {
                    if (!parent->last_child.empty()) {
                        if (!parent->counts) parent->counts = std::make_unique<std::unordered_map<std::string, uint64_t, sgcl::detail::KeyedHash, std::equal_to<>>>();
                        (*parent->counts)[parent->last_child] = parent->last_count;
                    }
                    uint64_t n = 1;
                    if (parent->counts) {
                        auto it = parent->counts->find(qname);
                        if (it != parent->counts->end()) n = it->second + 1;
                    }
                    parent->last_child.assign(qname);
                    parent->last_count = n;
                    e.index = n;
                }
            }
            // the namespace declarations it makes, before anything is read in it
            e.ns_decls = uint32_t(_ns.size());
            for (const Attr& a : attrs) {
                if (a.qname == "xmlns") {
                    _ns.emplace_back(std::string(), std::string(a.value));
                } else if (a.qname.starts_with("xmlns:")) {
                    _ns.emplace_back(std::string(a.qname.substr(6)), std::string(a.value));
                }
            }
            std::vector<Attr>& plain = _plain;   // reused: no allocation an element
            plain.clear();
            for (const Attr& a : attrs) {
                if (a.qname != "xmlns" && !a.qname.starts_with("xmlns:")) plain.push_back(a);
            }
            e.frames = uint32_t(_frames.size());
            e.scopes = uint32_t(_scopes.size());
            e.selected = uint32_t(_selections.size());
            e.waits = uint32_t(_waits.size());
            // which declaration
            int32_t name = _name_id(ns, local);
            bool assess = true;
            auto refuse = [&](std::string message) {
                _here(std::move(message));
                e.mode = Elem::Mode::skip;
            };
            if (!parent) {
                if (_root_done) {
                    e.mode = Elem::Mode::skip;
                    assess = false;
                } else {
                    e.decl = _global(_s.global_elements, ns, local);
                    if (e.decl < 0) {
                        if (_o.lax_unknown_root) {
                            e.mode = Elem::Mode::skip;
                        } else {
                            refuse("the root element " + _name(ns, local) + " is not declared in the schema");
                            return;
                        }
                        assess = false;
                    } else {
                        e.type = _s.elements[size_t(e.decl)].type;
                    }
                }
            } else if (parent->mode == Elem::Mode::skip) {
                e.mode = Elem::Mode::skip;
                assess = false;
            } else if (parent->mode == Elem::Mode::lax) {
                e.decl = _global(_s.global_elements, ns, local);
                if (e.decl >= 0) {
                    e.type = _s.elements[size_t(e.decl)].type;
                } else {
                    e.mode = Elem::Mode::lax;
                }
            } else if (parent->nil) {
                refuse("the element " + parent->qname + " is nil and holds " + std::string(qname));
                return;
            } else {
                const XsdType& pt = _s.types[size_t(parent->type)];
                std::string why;
                Match m;
                bool ok;
                if (pt.simple || pt.content == XsdContent::simple) {
                    why = "an element in " + parent->qname + ", whose type " + std::string(_type_name(parent->type)) + " has simple content";
                    ok = false;
                } else {
                    ok = _match(*parent, name, ns, m, why);
                }
                if (!ok) {
                    refuse("the element " + _name(ns, local) + " is not allowed here: " + why);
                    e.frames = uint32_t(_frames.size());
                    return;
                }
                if (m.decl >= 0) {
                    e.decl = m.decl;
                    e.type = _s.elements[size_t(m.decl)].type;
                } else {
                    const XsdWildcard& w = _s.wildcards[size_t(m.wildcard)];
                    if (w.process == XsdWildcard::Process::skip) {
                        e.mode = Elem::Mode::skip;
                        assess = false;
                    } else {
                        e.decl = _global(_s.global_elements, ns, local);
                        if (e.decl >= 0) {
                            e.type = _s.elements[size_t(e.decl)].type;
                        } else if (w.process == XsdWildcard::Process::strict) {
                            bool typed = false;
                            for (const Attr& a : plain) typed |= a.ns == XsiNamespace && a.local == "type";
                            if (!typed) {
                                refuse("the element " + _name(ns, local) + " has no declaration (the wildcard is strict)");
                                e.frames = uint32_t(_frames.size());
                                return;
                            }
                        } else {
                            e.mode = Elem::Mode::lax;
                        }
                    }
                }
            }
            // the parent's match may have grown its frames: this one's start after
            e.frames = uint32_t(_frames.size());
            if (assess) {
                _assess(e, plain);
                if (e.mode == Elem::Mode::lax) e.collect = false;
            }
            if (e.mode != Elem::Mode::skip || !_scopes.empty()) {
                if (e.mode == Elem::Mode::skip) _attr_keys.clear();
                _identities_start(e);
            }
        }

        void Validator::text(std::string_view t) {
            if (_stopped || _elems.empty()) return;
            _read += t.size();
            Elem& e = _elems.back();
            if (e.mode == Elem::Mode::skip) return;
            e.any_text = e.any_text || !t.empty();
            bool b = blank(t);
            if (e.collect || e.keep_text) {
                e.text += t;
            }
            if (!b) e.text_seen = true;
            if (e.mode == Elem::Mode::lax || e.text_reported) return;
            const XsdType& ty = _s.types[size_t(e.type)];
            if (e.nil && !b) {
                e.text_reported = true;
                _here("the element " + e.qname + " is nil and holds text");
            } else if (!ty.simple && ((ty.content == XsdContent::element_only && !b) || (ty.content == XsdContent::empty && !t.empty()))) {
                e.text_reported = true;
                _here("text in " + e.qname + ", whose type " + std::string(_type_name(e.type)) + " allows " + (ty.content == XsdContent::empty ? "no content" : "elements only"));
            }
        }

        void Validator::end() {
            if (_stopped || _elems.empty()) return;
            Elem& e = _elems.back();
            std::optional<std::string> value;
            if (e.mode != Elem::Mode::skip && e.type >= 0) {
                const XsdType& t = _s.types[size_t(e.type)];
                const XsdElement* d = e.decl >= 0 ? &_s.elements[size_t(e.decl)] : nullptr;
                if (e.nil) {
                    if (e.child_elements) _here("the element " + e.qname + " is nil and holds elements");
                } else if (e.mode == Elem::Mode::lax) {
                } else if (e.collect) {
                    int32_t st = t.simple ? e.type : t.simple_type;
                    std::string text = std::move(e.text);
                    const string* fixed_text = d && d->value >= 0 ? &_s.texts[size_t(d->value)] : nullptr;
                    if (!e.any_text && fixed_text) text.assign(fixed_text->as_string_view());
                    XsdValue v;
                    if (_value(st, text, v, [&] { return "the content of " + e.qname; })) {
                        // Part 1, 3.3.4 clause 5.2.2.2.2: the actual value
                        // matches the canonical form of the fixed value, so
                        // the two values are equal (as an attribute's, 3.5.4;
                        // a union's member each read as: fixed="1" is the
                        // boolean true, as the content 'true' is)
                        const XsdValue* fixed_value = d && d->fixed && d->fixed_value >= 0 ? &_s.values[size_t(d->fixed_value)] : nullptr;
                        if (fixed_value && xsd_compare(v, *fixed_value) != 0) {
                            _here("the content of " + e.qname + " is " + quoted(text) + ", not its fixed value");
                        }
                        _ids_of(st, v);
                        value = v.key();
                    }
                } else {
                    std::string why;
                    if (!_complete(e, why)) _here("the content of " + e.qname + " is incomplete: " + why);
                    // Part 1, 3.3.4 clause 5.2.2: a fixed value allows no
                    // element children, and the text is the value as written
                    if (d && d->fixed && t.content == XsdContent::mixed && e.child_elements) {
                        _here("the element " + e.qname + " has a fixed value and holds elements");
                    } else if (d && d->fixed && t.content == XsdContent::mixed && d->value >= 0 && e.text != _s.texts[size_t(d->value)] && e.any_text) {
                        _here("the content of " + e.qname + " is not its fixed value");
                    }
                }
            }
            _identities_end(e, value);
            _truncate(e.frames);
            _ns.resize(e.ns_decls);
            _split_live -= e.alt.size();
            _elems.pop_back();
            if (_elems.empty()) _root_done = true;
        }

        void Validator::finish() {
            if (_stopped) return;
            for (auto& r : _idrefs) {
                if (_stopped) break;
                if (!_ids.count(r.value)) _violation("the IDREF " + quoted(r.value) + " refers to no ID of the document", r.line, r.column, r.path);
            }
        }

        // Lines and columns of the offsets the reader gives, from the bytes
        // that passed (the stream's, as a tap sees them, or the text's): only
        // those after the last offset asked for are held
        class Positions {
        public:
            void feed(const char* p, size_t n) {
                if (_held_from + _window.size() != _fed) return;
                _window.append(p, n);
                _fed += n;
            }

            void whole(std::string_view text) noexcept {
                _text = text;
                _fed = text.size();
            }

            std::pair<uint32_t, uint32_t> at(uint64_t offset) {
                std::string_view data = _text.data() ? _text : std::string_view(_window);
                uint64_t base = _text.data() ? 0 : _held_from;
                if (offset < _at) offset = _at;
                uint64_t end = std::min<uint64_t>(offset, _fed);
                for (uint64_t i = _at; i < end; ++i) {
                    char c = data[size_t(i - base)];
                    if (c == '\n') {
                        ++_line;
                        _column = 0;
                    } else if ((uint8_t(c) & 0xC0) != 0x80) {
                        ++_column;
                    }
                }
                _at = end;
                if (!_text.data() && _at - _held_from > 4096 && _at - _held_from > _window.size() / 2) {
                    _window.erase(0, size_t(_at - _held_from));
                    _held_from = _at;
                }
                return {uint32_t(std::min<uint64_t>(_line + 1, UINT32_MAX)), uint32_t(std::min<uint64_t>(_column + 1, UINT32_MAX))};
            }

        private:
            std::string_view _text;
            std::string _window;
            uint64_t _held_from = 0;
            uint64_t _fed = 0;
            uint64_t _at = 0;
            uint64_t _line = 0;
            uint64_t _column = 0;
        };

        // A stream read through, its bytes shown to the positions. A
        // wrapper that hands the caller's memory on: it answers io's bounce
        // question with its source's answer (io::detail::SourceBounce), and
        // its async_read is the source's, so that the xml reader's refill
        // over a source with async_read alone is that source's async_read
        // on the reader's own buffer (encoding/detail/refill.h), not a
        // block of the bounce a piece (DESIGN 836)
        struct Tap {
        public:
            using families = sgcl::families<io::family::reader>;

            io::reader in;
            Positions* positions;   // the validation's frame, which outlives every read and waits for each

            expected<size_t, io::error> read(span<byte> buffer) {
                auto r = in.read(buffer);
                if (r && *r) positions->feed(reinterpret_cast<const char*>(buffer.data()), *r);
                return r;
            }

            async::task<expected<size_t, io::error>> async_read(slice<byte> buffer) {
                auto r = co_await in.async_read(buffer);
                if (r && *r) positions->feed(reinterpret_cast<const char*>(buffer.data()), *r);
                co_return r;
            }

        private:
            friend struct io::detail::SourceBounce;

            // an empty source is not asked (the question reads its
            // table): the answer no sends the read to Tap::read, where
            // the empty value throws its logic_error
            bool _reads_through_async(size_t request) const noexcept {
                return in && io::detail::reads_through_async(in, request);
            }
        };

        // The tokens as events: the pieces of a text joined across
        // comments (a tree's text node), and every text given, white space
        // too: an element of empty content has no character children at
        // all (Part 1, 3.4.4 clause 2.1), white space beside an instruction
        // or in a CDATA section included, and a simple content's value is
        // all its characters (a tree read with the default options has left
        // out white space beside an instruction; one read with
        // keep_whitespace has it all, and the same verdicts)
        void tokens(Validator& v, xml::reader& r, Positions& pos) {
            std::vector<Attr> attrs;
            std::string pending;
            bool has_pending = false;
            size_t depth = 0;
            auto flush = [&] {
                if (!has_pending) return;
                v.text(pending);
                pending.clear();
                has_pending = false;
            };
            while (!v.stopped()) {
                uint64_t offset = r.offset();
                auto t = r.next();
                if (!t) {
                    if (auto& e = r.last_error()) {
                        v.broken("the document is not well-formed: " + std::string(e->message().as_string_view()), e->line(), e->column());
                    }
                    break;
                }
                switch (t->type()) {
                    case xml::token::kind::start_element: {
                        flush();
                        attrs.clear();
                        for (auto& a : t->attributes()) {
                            std::string_view qn = a.name.as_string_view();
                            size_t c = qn.find(':');
                            attrs.push_back(Attr{a.namespace_uri.as_string_view(), c == std::string_view::npos ? qn : qn.substr(c + 1), qn, a.value.as_string_view()});
                        }
                        auto [line, column] = pos.at(offset);
                        v.start(t->namespace_uri().as_string_view(), t->local_name().as_string_view(), t->name().as_string_view(), attrs, line, column);
                        ++depth;
                        break;
                    }
                    case xml::token::kind::end_element:
                        flush();
                        v.end();
                        if (depth) --depth;
                        break;
                    case xml::token::kind::text:
                        if (depth) {
                            pending += t->text().as_string_view();
                            has_pending = true;
                        }
                        break;
                    case xml::token::kind::instruction:
                        flush();
                        break;
                    default:
                        break;
                }
            }
            v.finish();
        }
    }

    void xsd_validate_tree(const XsdSet& set, const xml& root, const validate_options& o, vector<schema_violation>& out) {
        Validator v(set, o, out);
        if (!root.is_element()) {
            v.broken("the document has no root element", 0, 0);
            return;
        }
        // an explicit stack: the node and the next child to visit
        sgcl::vector<xml> nodes;
        std::vector<size_t> next;
        std::vector<Attr> attrs;
        auto open = [&](const xml& e) {
            attrs.clear();
            for (auto& a : e.attributes()) {
                std::string_view qn = a.name.as_string_view();
                size_t c = qn.find(':');
                attrs.push_back(Attr{a.namespace_uri.as_string_view(), c == std::string_view::npos ? qn : qn.substr(c + 1), qn, a.value.as_string_view()});
            }
            string ns = e.namespace_uri(), local = e.local_name(), name = e.name();
            v.start(ns.as_string_view(), local.as_string_view(), name.as_string_view(), attrs, 0, 0);
            nodes.push_back(e);
            next.push_back(0);
        };
        open(root);
        while (!nodes.empty() && !v.stopped()) {
            xml cur = nodes.back();
            auto kids = cur.children();
            size_t& i = next.back();
            if (i == kids.size()) {
                nodes.pop_back();
                next.pop_back();
                v.end();
                continue;
            }
            xml k = kids[i++];
            if (k.is_element()) {
                open(k);
            } else if (k.is_text()) {
                string t = k.text();
                v.text(t.as_string_view());
            }
        }
        v.finish();
    }

    namespace {
        // The reader of a text or a stream nests one level deeper than the
        // validation: the validator's own check of max_depth is the one that
        // fires, with its violation, at any max_depth (the reader's default
        // of 512 refused a valid document deeper than that as not
        // well-formed: the module review's C2)
        xml::options reader_options(const validate_options& o) noexcept {
            xml::options r;
            r.max_depth = o.max_depth == UINT32_MAX ? UINT32_MAX : o.max_depth + 1;
            return r;
        }
    }

    void xsd_validate_text(const XsdSet& set, const string& text, const validate_options& o, vector<schema_violation>& out, uint64_t* work) {
        Validator v(set, o, out);
        Positions pos;
        pos.whole(text.as_string_view());
        xml::reader r(text, reader_options(o));
        tokens(v, r, pos);
        if (work) *work = v.work();
    }

    void xsd_validate_stream(const XsdSet& set, const io::reader& in, const validate_options& o, vector<schema_violation>& out) {
        Validator v(set, o, out);
        Positions pos;
        xml::reader r{io::reader(Tap{in, &pos}), reader_options(o)};   // the tap copied into a managed object of its own; pos outlives every read (this frame)
        tokens(v, r, pos);
    }
}
