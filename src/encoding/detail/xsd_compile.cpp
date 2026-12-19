//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML Schema 1.0 Part 1 (Structures): schema documents read (their
// includes, imports and redefinitions through the options' file tree),
// flattened into plain nodes, their components made and every reference
// resolved, derivations done in the order of their bases, value
// constraints checked; then the content models' tables (xsd_particles.cpp).
//
// Nothing here recurses on the documents: a document is flattened with an
// explicit stack, a component that holds another (an anonymous type, a
// nested particle, a local element) gets its slot at once and is queued,
// and the derivations run in an order found by an iterative walk; a chain
// (bases, substitution heads, unions in unions) longer than MaxChain is
// refused.
#include <src/encoding/detail/xsd_compile.h>

#include <src/encoding/detail/xsd_regex.h>
#include <src/encoding/detail/xsd_types.h>

#include <sgcl/core/detail/work_budget.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/txt/regex.h>
#include <src/encoding/detail/xsd_model.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    std::string xsd_build_tables(XsdSchema& s, sgcl::detail::WorkBudget& budget, size_t max_entries);

    namespace {
        struct Fault {
            std::string what;
        };

        [[noreturn]] void fail(std::string what) {
            throw Fault{std::move(what)};
        }

        constexpr uint32_t MaxChain = 256;      // bases, substitution heads, unions inside unions
        constexpr uint32_t MaxUnionDepth = 32;
        // The member checks a value of a union may take: its members
        // flattened (unions inside opened, each type once) and those of the
        // unions with facets of their own among them, which are tried as
        // themselves; real unions take a few. A union of restricted unions
        // of restricted unions doubles at each level and is refused here
        // rather than tried member by member at every value
        constexpr uint64_t MaxUnionCost = 1u << 16;
        // The patterns' memory in units of 16 bytes: a multiple of the
        // documents' bytes, and a floor for a small schema of patterns of
        // Unicode categories (a class of \p{L} or \w is ~500 units of
        // translated text and ~500 of program; 2^18 units, 4 MB, hold ~250
        // of them: a 2.2 KB schema of 12 common patterns takes 16 305).
        // Measured 2026-10-18 (programs and translated texts): KSeF FA(3)
        // 0.024 units a byte (21 patterns), XHTML 1.0 strict 0.037, UBL 2.1
        // and SAML 2.0 none: the multiple is 50 times the most a real
        // schema took
        constexpr uint64_t PatternUnitsPerByte = 2;
        constexpr size_t PatternUnitsFloor = size_t(1) << 18;

        bool is_ws(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r';
        }

        std::string_view trim(std::string_view s) noexcept {
            while (!s.empty() && is_ws(s.front())) s.remove_prefix(1);
            while (!s.empty() && is_ws(s.back())) s.remove_suffix(1);
            return s;
        }

        // The tokens of a list value (white space separated)
        std::vector<std::string_view> tokens(std::string_view s) {
            std::vector<std::string_view> out;
            size_t i = 0;
            while (i < s.size()) {
                while (i < s.size() && is_ws(s[i])) ++i;
                size_t b = i;
                while (i < s.size() && !is_ws(s[i])) ++i;
                if (i > b) out.push_back(s.substr(b, i - b));
            }
            return out;
        }

        std::string cut(std::string_view s) {
            return s.size() <= 64 ? std::string(s) : std::string(s.substr(0, 64)) + "...";
        }

        struct SAttr {
            bool qualified = false;   // in a namespace (a schema's own attributes are in none)
            std::string local;
            std::string value;
        };

        // An element of a schema document, flattened
        struct SNode {
            bool xs = false;             // in the XML Schema namespace
            int32_t ns = -1;             // its namespace, in the compiler's table of them
            std::string local;
            std::vector<SAttr> attrs;
            std::vector<int32_t> kids;   // its element children, in order
            int32_t parent = -1;
            int32_t scope = -1;          // the innermost namespace declaration in scope
            int32_t doc = -1;

            bool is(std::string_view l) const noexcept {
                return xs && local == l;
            }

            const std::string* attr(std::string_view l) const noexcept {
                for (auto& a : attrs) {
                    if (!a.qualified && a.local == l) return &a.value;
                }
                return nullptr;
            }
        };

        struct SScope {
            int32_t parent;
            std::string prefix;
            std::string uri;
        };

        // A name resolved for a lookup, as XsdName::key() spells it
        struct SName {
            std::string ns;
            std::string local;
            std::string key() const {
                return ns.empty() ? local : "{" + ns + "}" + local;
            }
        };

        struct SDoc {
            std::string location;
            std::string tns;
            bool chameleon = false;
            bool qualified_elements = false;
            bool qualified_attributes = false;
            uint8_t block_default = 0;
            uint8_t final_default = 0;
            int32_t root = -1;
        };

        enum class Comp : uint8_t {
            type,
            element,
            attribute,
            group,
            attribute_group
        };

        // A redefinition: inside it, its own name means what it replaced
        struct Ctx {
            Comp comp;
            std::string self;
            std::string alias;
        };

        struct UseRaw {
            int32_t attribute = -1;
            bool required = false;
            bool prohibited = false;
            std::optional<std::string> def;
            std::optional<std::string> fixed;
            int32_t node = -1;
        };

        struct Uses {
            std::vector<UseRaw> own;
            std::vector<int32_t> groups;            // attribute groups referred to
            std::optional<XsdWildcard> wildcard;    // the own anyAttribute
            bool has_wildcard = false;
        };

        struct AttrGroup {
            std::string name;
            int32_t node = -1;
            int32_t ctx = -1;
            uint8_t state = 0;   // 0 new, 1 on the walk, 2 done
            Uses raw;
            std::vector<UseRaw> uses;
            std::optional<XsdWildcard> wildcard;
        };

        struct TypeRaw {
            int32_t node = -1;
            int32_t ctx = -1;
            uint8_t state = 2;           // 0 new, 1 on the walk, 2 done (built-ins)
            int32_t deriv = -1;          // restriction, extension, list, union
            bool simple_content = false;
            bool complex_content = false;
            bool extension = false;
            int32_t particle = -1;       // the own particle
            bool mixed = false;
            int32_t inline_simple = -1;  // a simpleContent restriction's simpleType
            std::vector<int32_t> deps;
            int32_t uses = -1;           // a complex type's attributes as written (Compiler::_type_uses)
            uint32_t union_depth = 0;
            uint64_t union_cost = 1;     // the member checks a value of it takes at most (a union's flattened members, theirs)
            uint32_t chain = 0;          // the derivation steps to anyType
        };

        struct IdRaw {
            int32_t node = -1;
            int32_t element = -1;
            std::string refer;   // a keyref's, as written
        };

        struct Work {
            enum class Kind : uint8_t {
                simple,
                complex,
                element,
                attribute,
                particle,
                group,
                attribute_group
            } kind;
            int32_t node;
            int32_t slot;
            int32_t ctx;
            bool global = false;
        };

        class Compiler {
        public:
            Compiler(const schema_options& o, XsdSet& out)
            : _o(o), _set(out), _s(out.s) {
            }

            void run(const std::vector<XsdSource>& given) {
                xsd_add_builtins(_s);
                _raw.resize(_s.types.size());
                _add_xml_namespace();
                _load(given);
                for (size_t d = 0; d < _docs.size(); ++d) {
                    _register(int32_t(d));
                }
                for (int32_t r : _redefines) {
                    _register_redefine(r);
                }
                while (!_queue.empty()) {
                    Work w = _queue.front();
                    _queue.pop_front();
                    _do(w);
                }
                _resolve_identities();
                for (size_t g = 0; g < _groups.size(); ++g) {
                    _attribute_group(int32_t(g));
                }
                _derive_all();
                _substitutions();
                _names();
                _sort_uses();
                if (_budget.exhausted()) {
                    fail("the schema is too large to compile (its work budget)");
                }
                // the tables' entries: twice the documents' bytes (a real schema
                // makes about one for every 30 bytes), never under 64 Ki
                if (auto e = xsd_build_tables(_s, _budget, size_t(std::min<uint64_t>(_bytes * 2, SIZE_MAX / 2)) + 65536); !e.empty()) {
                    fail(e);
                }
                _element_values();
                _attributes_after();
                _s.target_namespace = _docs.empty() ? std::string() : _docs[0].tns;
            }

        private:
            const schema_options& _o;
            XsdSet& _set;
            XsdSchema& _s;
            std::vector<SNode> _nodes;
            std::vector<std::string> _uris;   // the namespaces of the documents' elements, each once
            XsdWorkIndex _uri_index;
            std::vector<SScope> _scopes;
            std::vector<SDoc> _docs;
            std::vector<Ctx> _ctxs;
            std::vector<TypeRaw> _raw;
            vector<Uses> _type_uses;       // managed: a Uses holds a wildcard, whose lists are (xsd_model.h)
            vector<AttrGroup> _groups;
            std::vector<IdRaw> _ids;
            std::vector<int32_t> _redefines;   // xs:redefine nodes
            std::deque<Work> _queue;
            string _last_ns;   // _ns
            XsdWorkIndex _identity_names;
            XsdWorkIndex _pattern_index;
            std::set<std::string> _loaded;     // locations read
            uint64_t _bytes = 0;
            sgcl::detail::WorkBudget _budget{0};
            size_t _pattern_units = 0;
            size_t _union_entries = 0;           // the unions' flattened members, all together
            int32_t _xml_attributes[4] = {-1, -1, -1, -1};   // the built-in xml:lang, space, base, id while no document declares them
            std::map<std::pair<int32_t, int32_t>, int32_t> _fixed_values;   // (attribute, text) -> its fixed value (XsdSchema::values)

            int32_t _text(std::string t) {
                _s.texts.push_back(std::move(t));
                return int32_t(_s.texts.size() - 1);
            }

            // What a compile-time value check took (a union's members tried,
            // patterns matched), charged to the compile's budget
            void _charge(uint64_t work) {
                if (!_budget.spend(work + 1)) fail("the schema is too large to compile (its work budget)");
            }

            // An enumeration's entry: its texts in order, its values' keys sorted
            int32_t _enumeration(vector<string> texts, const std::vector<XsdValue>& values) {
                XsdEnumeration en;
                en.texts = std::move(texts);
                en.keys.reserve(values.size());
                for (auto& v : values) en.keys.push_back(xsd_equality_key(v));
                std::sort(en.keys.begin(), en.keys.end());
                en.keys.erase(std::unique(en.keys.begin(), en.keys.end()), en.keys.end());
                _s.enumerations.push_back(std::move(en));
                return int32_t(_s.enumerations.size() - 1);
            }

            int32_t _uri(std::string_view u) {
                auto it = _uri_index.find(u);
                if (it != _uri_index.end()) return it->second;
                _uris.emplace_back(u);
                _uri_index.emplace(std::string(u), int32_t(_uris.size() - 1));
                return int32_t(_uris.size() - 1);
            }

            // ---- components counted against max_components

            void _count() {
                size_t n = _s.types.size() + _s.elements.size() + _s.attributes.size() + _s.particles.size() + _s.identities.size();
                if (n >= _o.max_components) {
                    fail("the schema has more than " + std::to_string(_o.max_components) + " components (schema_options::max_components)");
                }
            }

            int32_t _new_type(XsdName name, bool simple) {
                _count();
                XsdType t;
                t.name = std::move(name);
                t.simple = simple;
                _s.types.push_back(std::move(t));
                _raw.emplace_back();
                _raw.back().state = 0;
                return int32_t(_s.types.size() - 1);
            }

            int32_t _new_particle() {
                _count();
                _s.particles.emplace_back();
                return int32_t(_s.particles.size() - 1);
            }

            int32_t _new_element() {
                _count();
                _s.elements.emplace_back();
                return int32_t(_s.elements.size() - 1);
            }

            int32_t _new_attribute() {
                _count();
                _s.attributes.emplace_back();
                return int32_t(_s.attributes.size() - 1);
            }

            // ---- the XML namespace's attributes (xml:lang, xml:space, xml:base, xml:id)

            void _add_xml_namespace() {
                auto global = [&](const char* name, int32_t type) {
                    int32_t a = _new_attribute();
                    _s.attributes[size_t(a)].name = XsdName{std::string(XmlNamespace), name};
                    _s.attributes[size_t(a)].type = type;
                    _s.global_attributes[_s.attributes[size_t(a)].name.key()] = a;
                    return a;
                };
                auto builtin = [&](const char* type) {
                    return _s.global_types.at(XsdName{std::string(XsNamespace), type}.key());
                };
                // xml:lang is a union of language and the empty string; language alone
                // refuses "" which xml:lang="" means (no language): a string here
                _xml_attributes[0] = global("lang", builtin("string"));
                int32_t space = _new_type(XsdName{std::string(XmlNamespace), ""}, true);
                {
                    int32_t nc = builtin("NCName");
                    _copy_simple(space, nc);
                    XsdType& t = _s.types[size_t(space)];
                    t.base = nc;
                    std::vector<XsdValue> values;
                    XsdContext none;
                    for (const char* v : {"default", "preserve"}) {
                        values.emplace_back();
                        xsd_parse_primitive(XsdPrim::string, v, none, values.back());
                    }
                    int32_t en = _enumeration({"default", "preserve"}, values);
                    _s.facets[size_t(xsd_own_facets(_s, space))].enumeration = en;
                    _raw[size_t(space)].state = 2;
                    _s.types[size_t(space)].resolved = true;
                }
                _xml_attributes[1] = global("space", space);
                _xml_attributes[2] = global("base", builtin("anyURI"));
                _xml_attributes[3] = global("id", builtin("ID"));
            }

            // A document of the XML namespace declares one of its
            // attributes (xml.xsd in the set): its declaration takes the
            // built-in one's place, once
            void _replace_xml_attribute(const std::string& key) {
                auto it = _s.global_attributes.find(key);
                if (it == _s.global_attributes.end()) return;
                for (int32_t& b : _xml_attributes) {
                    if (b >= 0 && b == it->second) {
                        _s.global_attributes.erase(it);
                        b = -1;
                        return;
                    }
                }
            }

            // ---- documents

            struct Load {
                std::string text;
                bool has_text = false;
                std::string location;
                enum class Kind : uint8_t {
                    root,
                    include,
                    import,
                    redefine
                } kind = Kind::root;
                std::string expected_ns;   // include: the includer's; import: the namespace attribute's
                bool import_ns_given = false;
                int32_t redefine = -1;     // the xs:redefine node of a redefinition
            };

            static bool _network(std::string_view loc) noexcept {
                return loc.find("://") != std::string_view::npos || loc.starts_with("urn:");
            }

            // A location relative to the document naming it, in the tree's names
            static std::optional<std::string> _join(std::string_view base, std::string_view loc) {
                if (loc.empty() || loc.front() == '/' || loc.find('\\') != std::string_view::npos || loc.find(':') != std::string_view::npos) {
                    return std::nullopt;
                }
                std::vector<std::string> parts;
                size_t slash = base.rfind('/');
                std::string_view dir = slash == std::string_view::npos ? std::string_view() : base.substr(0, slash);
                auto add = [&](std::string_view path) {
                    size_t i = 0;
                    while (i <= path.size()) {
                        size_t e = path.find('/', i);
                        if (e == std::string_view::npos) e = path.size();
                        std::string_view part = path.substr(i, e - i);
                        if (part.empty() || part == ".") {
                        } else if (part == "..") {
                            if (parts.empty()) return false;
                            parts.pop_back();
                        } else {
                            parts.emplace_back(part);
                        }
                        i = e + 1;
                    }
                    return true;
                };
                if (!add(dir) || !add(loc) || parts.empty()) {
                    return std::nullopt;
                }
                std::string out;
                for (auto& p : parts) {
                    out += (out.empty() ? "" : "/") + p;
                }
                return out;
            }

            void _load(const std::vector<XsdSource>& given) {
                std::deque<Load> pending;
                for (auto& g : given) {
                    Load l;
                    l.text = g.text;
                    l.has_text = true;
                    l.location = g.location;
                    pending.push_back(std::move(l));
                }
                while (!pending.empty()) {
                    Load l = std::move(pending.front());
                    pending.pop_front();
                    if (!l.has_text) {
                        if (!_o.resolve) {
                            if (l.kind == Load::Kind::import) continue;
                            fail("'" + cut(l.location) + "': no file tree to read it from (schema_options::resolve)");
                        }
                        auto t = _o.resolve->read_text(string(l.location));
                        if (!t) {
                            if (l.kind == Load::Kind::import) continue;   // an import's location is a hint
                            fail("'" + cut(l.location) + "' could not be read: " + std::string(t.error().message().as_string_view()));
                        }
                        l.text = std::string(t->as_string_view());
                    }
                    if (!l.location.empty()) {
                        // a document included twice (or into itself) is read
                        // once; a chameleon once into each namespace
                        if (_loaded.count(l.location) || _loaded.count(l.location + "\n" + l.expected_ns)) {
                            continue;
                        }
                    }
                    if (_docs.size() >= _o.max_documents) {
                        fail("more than " + std::to_string(_o.max_documents) + " schema documents (schema_options::max_documents)");
                    }
                    _bytes += l.text.size();
                    int32_t d = _read(l);
                    if (!l.location.empty()) {
                        _loaded.insert(_docs[size_t(d)].chameleon ? l.location + "\n" + _docs[size_t(d)].tns : l.location);
                    }
                    // its includes, imports and redefinitions
                    const SNode& root = _nodes[size_t(_docs[size_t(d)].root)];
                    std::vector<int32_t> kids = root.kids;
                    for (int32_t k : kids) {
                        const SNode& n = _nodes[size_t(k)];
                        if (!(n.is("include") || n.is("import") || n.is("redefine"))) continue;
                        const std::string* loc = n.attr("schemaLocation");
                        Load next;
                        if (n.is("import")) {
                            next.kind = Load::Kind::import;
                            const std::string* ns = n.attr("namespace");
                            next.expected_ns = ns ? std::string(trim(*ns)) : std::string();
                            if (next.expected_ns == _docs[size_t(d)].tns) {
                                fail("an xs:import of the importing document's own namespace '" + cut(next.expected_ns) + "'");
                            }
                            std::string where;
                            if (loc) {
                                where = std::string(trim(*loc));
                            } else if (auto it = _o.locations.find(string(next.expected_ns)); it != _o.locations.end()) {
                                where = std::string(it->second.as_string_view());
                            }
                            if (where.empty() || _network(where)) continue;
                            auto joined = _join(l.location, where);
                            if (!joined) continue;
                            next.location = *joined;
                        } else {
                            next.kind = n.is("include") ? Load::Kind::include : Load::Kind::redefine;
                            next.expected_ns = _docs[size_t(d)].tns;
                            if (!loc) fail("an xs:" + n.local + " without schemaLocation");
                            std::string where(trim(*loc));
                            if (_network(where)) {
                                if (next.kind == Load::Kind::redefine) fail("xs:redefine of a network location '" + cut(where) + "'");
                                continue;
                            }
                            auto joined = _join(l.location, where);
                            if (!joined) fail("'" + cut(where) + "' is outside the schema's file tree");
                            next.location = *joined;
                            if (next.kind == Load::Kind::redefine) {
                                next.redefine = k;
                                _redefines.push_back(k);
                            }
                        }
                        pending.push_back(std::move(next));
                    }
                }
                _budget = sgcl::detail::WorkBudget::for_input(_bytes, 256, 1u << 20);
            }

            // A document parsed and flattened; its index
            int32_t _read(const Load& l) {
                auto parsed = xml::parse(std::string_view(l.text));
                if (!parsed) {
                    auto& e = parsed.error();
                    fail((l.location.empty() ? std::string("a schema document") : "'" + cut(l.location) + "'") + " is not well-formed XML: " +
                         std::string(e.message().as_string_view()) + " (line " + std::to_string(e.line()) + ")");
                }
                SDoc doc;
                doc.location = l.location;
                int32_t d = int32_t(_docs.size());
                // flattened with an explicit stack: (node, parent)
                sgcl::vector<xml> stack;
                std::vector<int32_t> parents;
                stack.push_back(*parsed);
                parents.push_back(-1);
                int32_t root = -1;
                while (!stack.empty()) {
                    xml e = stack.back();
                    int32_t parent = parents.back();
                    stack.pop_back();
                    parents.pop_back();
                    int32_t id = int32_t(_nodes.size());
                    _nodes.emplace_back();
                    {
                        SNode& n = _nodes.back();
                        string uri = e.namespace_uri();
                        n.xs = uri.as_string_view() == XsNamespace;
                        n.ns = _uri(uri.as_string_view());
                        n.local = std::string(e.local_name().as_string_view());
                        n.parent = parent;
                        n.doc = d;
                        n.scope = parent >= 0 ? _nodes[size_t(parent)].scope : -1;
                    }
                    for (auto& a : e.attributes()) {
                        std::string_view name = a.name.as_string_view();
                        if (name == "xmlns" || name.starts_with("xmlns:")) {
                            SScope sc;
                            sc.parent = _nodes[size_t(id)].scope;
                            sc.prefix = name == "xmlns" ? std::string() : std::string(name.substr(6));
                            sc.uri = std::string(a.value.as_string_view());
                            _scopes.push_back(std::move(sc));
                            _nodes[size_t(id)].scope = int32_t(_scopes.size() - 1);
                            continue;
                        }
                        SAttr sa;
                        sa.qualified = !a.namespace_uri.as_string_view().empty();
                        size_t colon = name.find(':');
                        sa.local = std::string(colon == std::string_view::npos ? name : name.substr(colon + 1));
                        sa.value = std::string(a.value.as_string_view());
                        _nodes[size_t(id)].attrs.push_back(std::move(sa));
                    }
                    if (parent >= 0) {
                        _nodes[size_t(parent)].kids.push_back(id);
                    } else {
                        root = id;
                    }
                    auto kids = e.children();
                    for (size_t k = kids.size(); k-- > 0;) {
                        if (kids[k].is_element()) {
                            stack.push_back(kids[k]);
                            parents.push_back(id);
                        }
                    }
                }
                const SNode& r = _nodes[size_t(root)];
                if (!r.is("schema")) {
                    fail("the root element of a schema document is {" + cut(_uris[size_t(r.ns)]) + "}" + cut(r.local) + ", not xs:schema");
                }
                doc.root = root;
                const std::string* tns = r.attr("targetNamespace");
                if (tns) {
                    doc.tns = std::string(trim(*tns));
                    if (doc.tns.empty()) fail("targetNamespace=\"\" (absent is written by leaving it out)");
                }
                switch (l.kind) {
                    case Load::Kind::root: break;
                    case Load::Kind::include:
                    case Load::Kind::redefine:
                        if (!tns) {
                            doc.tns = l.expected_ns;
                            doc.chameleon = !l.expected_ns.empty();
                        } else if (doc.tns != l.expected_ns) {
                            fail("'" + cut(l.location) + "' has the target namespace '" + cut(doc.tns) + "', not the including document's '" + cut(l.expected_ns) + "'");
                        }
                        break;
                    case Load::Kind::import:
                        if (doc.tns != l.expected_ns) {
                            fail("'" + cut(l.location) + "' has the target namespace '" + cut(doc.tns) + "', not the imported '" + cut(l.expected_ns) + "'");
                        }
                        break;
                }
                auto form = [&](const char* a) {
                    const std::string* v = r.attr(a);
                    if (!v) return false;
                    std::string_view t = trim(*v);
                    if (t == "qualified") return true;
                    if (t == "unqualified") return false;
                    fail(std::string(a) + "=\"" + cut(t) + "\" is neither qualified nor unqualified");
                };
                doc.qualified_elements = form("elementFormDefault");
                doc.qualified_attributes = form("attributeFormDefault");
                if (auto v = r.attr("blockDefault")) doc.block_default = _derivations(*v, DeriveExtension | DeriveRestriction | DeriveSubstitution, "blockDefault");
                if (auto v = r.attr("finalDefault")) doc.final_default = _derivations(*v, DeriveExtension | DeriveRestriction | DeriveList | DeriveUnion, "finalDefault");
                _docs.push_back(std::move(doc));
                _s.documents.push_back(l.location);
                return d;
            }

            static uint8_t _derivations(std::string_view v, uint8_t allowed, const char* what) {
                v = trim(v);
                if (v == "#all") return allowed;
                uint8_t out = 0;
                for (auto t : tokens(v)) {
                    uint8_t bit = t == "extension" ? DeriveExtension : t == "restriction" ? DeriveRestriction : t == "substitution" ? DeriveSubstitution
                                : t == "list" ? DeriveList : t == "union" ? DeriveUnion : 0;
                    if (!(bit & allowed)) fail(std::string(what) + ": '" + cut(t) + "' is not allowed here");
                    out |= bit;
                }
                return out;
            }

            // ---- names

            // A prefix's namespace at a node
            bool _lookup(int32_t node, std::string_view prefix, std::string& ns) {
                if (prefix == "xml") {
                    ns = XmlNamespace;
                    return true;
                }
                for (int32_t sc = _nodes[size_t(node)].scope; sc >= 0; sc = _scopes[size_t(sc)].parent) {
                    if (!_budget.spend()) fail("the schema is too large to compile (its work budget)");
                    if (_scopes[size_t(sc)].prefix == prefix) {
                        ns = _scopes[size_t(sc)].uri;
                        return !(ns.empty() && !prefix.empty());
                    }
                }
                ns.clear();
                return prefix.empty();
            }

            // A QName attribute's value at a node, resolved (a chameleon
            // document's names of no namespace are its includer's)
            // (the key of a reference, looked up and dropped: plain text)
            SName _qname(int32_t node, std::string_view v) {
                v = trim(v);
                if (!xsd_is_qname(v)) fail("'" + cut(v) + "' is not a QName");
                size_t colon = v.find(':');
                SName n;
                std::string_view prefix = colon == std::string_view::npos ? std::string_view() : v.substr(0, colon);
                n.local = std::string(colon == std::string_view::npos ? v : v.substr(colon + 1));
                if (!_lookup(node, prefix, n.ns)) fail("the prefix '" + cut(prefix) + "' of '" + cut(v) + "' is bound to no namespace");
                const SDoc& d = _docs[size_t(_nodes[size_t(node)].doc)];
                if (n.ns.empty() && d.chameleon) n.ns = d.tns;
                return n;
            }

            std::string _key(int32_t ctx, Comp comp, const SName& n) const {
                std::string k = n.key();
                if (ctx >= 0 && _ctxs[size_t(ctx)].comp == comp && _ctxs[size_t(ctx)].self == k) {
                    return _ctxs[size_t(ctx)].alias;
                }
                return k;
            }

            int32_t _find(const XsdIndex& index, int32_t ctx, Comp comp, int32_t node, std::string_view v, const char* what) {
                SName n = _qname(node, v);
                auto it = index.find(_key(ctx, comp, n));
                if (it == index.end()) {
                    fail(std::string(what) + " " + n.key() + " is not declared in the schema");
                }
                return it->second;
            }

            int32_t _type_ref(int32_t node, int32_t ctx, std::string_view v) {
                return _find(_s.global_types, ctx, Comp::type, node, v, "the type");
            }

            std::string _name_of(int32_t node) {
                const std::string* n = _nodes[size_t(node)].attr("name");
                if (!n) fail("xs:" + _nodes[size_t(node)].local + " without a name");
                std::string_view t = trim(*n);
                if (!xsd_is_ncname(t)) fail("'" + cut(t) + "' is not an NCName (the name of an xs:" + _nodes[size_t(node)].local + ")");
                return std::string(t);
            }

            const std::string& _tns(int32_t node) const {
                return _docs[size_t(_nodes[size_t(node)].doc)].tns;
            }

            // A namespace for a component's name: the one string the names
            // of a namespace share (most schemas have one, so one entry)
            const string& _ns(const std::string& tns) {
                if (_last_ns.as_string_view() != tns) _last_ns = string(tns);
                return _last_ns;
            }

            // ---- registration of the top-level components

            void _register_one(int32_t k, int32_t ctx, bool redefinition) {
                const SNode& n = _nodes[size_t(k)];
                if (!n.xs) return;   // a foreign element at the top: ignored (appinfo-like)
                if (n.local == "annotation" || n.local == "include" || n.local == "import" || n.local == "redefine") return;
                std::string name = _name_of(k);
                XsdName qn{_ns(_tns(k)), name};
                std::string key = qn.key();
                auto place = [&](XsdIndex& index, Comp comp, const char* what) -> bool {
                    auto it = index.find(key);
                    if (it != index.end()) {
                        if (!redefinition) fail("two global " + std::string(what) + "s named " + key);
                        // the original kept under a name of its own, its
                        // redefinition's own name inside it referring to it
                        std::string alias = key + "#" + std::to_string(_ctxs.size());
                        index[alias] = it->second;
                        _ctxs.push_back(Ctx{comp, key, alias});
                        return true;
                    }
                    if (redefinition) fail("xs:redefine of " + key + ", which the redefined document does not have");
                    return false;
                };
                (void)ctx;
                if (n.local == "simpleType" || n.local == "complexType") {
                    int32_t c = -1;
                    if (place(_s.global_types, Comp::type, "type")) c = int32_t(_ctxs.size() - 1);
                    int32_t t = _new_type(qn, n.local == "simpleType");
                    _raw[size_t(t)].node = k;
                    _raw[size_t(t)].ctx = c;
                    _s.global_types[key] = t;
                    _queue.push_back(Work{n.local == "simpleType" ? Work::Kind::simple : Work::Kind::complex, k, t, c});
                } else if (n.local == "element") {
                    if (redefinition) fail("xs:redefine holds an element");
                    place(_s.global_elements, Comp::element, "element");
                    int32_t e = _new_element();
                    _s.elements[size_t(e)].name = qn;
                    _s.elements[size_t(e)].global = true;
                    _s.global_elements[key] = e;
                    _queue.push_back(Work{Work::Kind::element, k, e, -1, true});
                } else if (n.local == "attribute") {
                    if (redefinition) fail("xs:redefine holds an attribute");
                    if (qn.ns == XmlNamespace) _replace_xml_attribute(key);
                    place(_s.global_attributes, Comp::attribute, "attribute");
                    int32_t a = _new_attribute();
                    _s.attributes[size_t(a)].name = qn;
                    _s.global_attributes[key] = a;
                    _queue.push_back(Work{Work::Kind::attribute, k, a, -1, true});
                } else if (n.local == "group") {
                    int32_t c = -1;
                    if (place(_s.global_groups, Comp::group, "group")) c = int32_t(_ctxs.size() - 1);
                    int32_t p = _new_particle();
                    _s.particles[size_t(p)].group = key;
                    _s.global_groups[key] = p;
                    _queue.push_back(Work{Work::Kind::group, k, p, c});
                } else if (n.local == "attributeGroup") {
                    int32_t c = -1;
                    if (place(_s.global_attribute_groups, Comp::attribute_group, "attribute group")) c = int32_t(_ctxs.size() - 1);
                    AttrGroup g;
                    g.name = key;
                    g.node = k;
                    g.ctx = c;
                    _groups.push_back(std::move(g));
                    _s.global_attribute_groups[key] = int32_t(_groups.size() - 1);
                    _queue.push_back(Work{Work::Kind::attribute_group, k, int32_t(_groups.size() - 1), c});
                } else if (n.local == "notation") {
                    if (redefinition) fail("xs:redefine holds a notation");
                    if (_s.notations.count(key)) fail("two notations named " + key);
                    if (!n.attr("public") && !n.attr("system")) fail("the notation " + key + " has neither public nor system");
                    _s.notations[key] = 0;
                } else {
                    fail("xs:" + n.local + " is not a top-level component of xs:schema");
                }
            }

            void _register(int32_t d) {
                std::vector<int32_t> kids = _nodes[size_t(_docs[size_t(d)].root)].kids;
                for (int32_t k : kids) {
                    _register_one(k, -1, false);
                }
            }

            void _register_redefine(int32_t r) {
                std::vector<int32_t> kids = _nodes[size_t(r)].kids;
                for (int32_t k : kids) {
                    _register_one(k, -1, true);
                }
            }

            // ---- the queue

            void _do(const Work& w) {
                switch (w.kind) {
                    case Work::Kind::simple: _simple(w.node, w.slot, w.ctx); break;
                    case Work::Kind::complex: _complex(w.node, w.slot, w.ctx); break;
                    case Work::Kind::element: _element(w.node, w.slot, w.ctx, w.global); break;
                    case Work::Kind::attribute: _attribute(w.node, w.slot, w.ctx, w.global); break;
                    case Work::Kind::particle: _particle(w.node, w.slot, w.ctx); break;
                    case Work::Kind::group: _group(w.node, w.slot, w.ctx); break;
                    case Work::Kind::attribute_group: {
                        Uses u;
                        _uses_of(w.node, w.ctx, u, w.slot);
                        _groups[size_t(w.slot)].raw = std::move(u);
                        break;
                    }
                }
            }

            // The element children of a node but annotations
            std::vector<int32_t> _content(int32_t node) {
                std::vector<int32_t> out;
                for (int32_t k : _nodes[size_t(node)].kids) {
                    const SNode& n = _nodes[size_t(k)];
                    if (!n.xs) fail("{" + cut(_uris[size_t(n.ns)]) + "}" + cut(n.local) + " inside xs:" + _nodes[size_t(node)].local);
                    if (n.local != "annotation") out.push_back(k);
                }
                return out;
            }

            int32_t _anonymous(int32_t node, int32_t ctx, bool simple) {
                int32_t t = _new_type(XsdName{_ns(_tns(node)), string()}, simple);
                _raw[size_t(t)].node = node;
                _raw[size_t(t)].ctx = ctx;
                _queue.push_back(Work{simple ? Work::Kind::simple : Work::Kind::complex, node, t, ctx});
                return t;
            }

            void _simple(int32_t node, int32_t t, int32_t ctx) {
                const SNode& n = _nodes[size_t(node)];
                if (n.attr("name") && n.parent >= 0 && !_nodes[size_t(n.parent)].is("schema") && !_nodes[size_t(n.parent)].is("redefine")) {
                    fail("a local xs:simpleType has a name");
                }
                const SDoc& d = _docs[size_t(n.doc)];
                uint8_t final = uint8_t(d.final_default & (DeriveRestriction | DeriveList | DeriveUnion));
                if (auto v = n.attr("final")) final = _derivations(*v, DeriveRestriction | DeriveList | DeriveUnion, "final");
                _s.types[size_t(t)].final = final;
                auto content = _content(node);
                if (content.size() != 1) fail("xs:simpleType " + xsd_type_name(_s, t) + " holds " + std::to_string(content.size()) + " of restriction, list and union");
                int32_t c = content[0];
                const SNode& cn = _nodes[size_t(c)];
                TypeRaw& r = _raw[size_t(t)];
                r.deriv = c;
                if (cn.is("restriction")) {
                    const std::string* base = cn.attr("base");
                    int32_t inline_type = -1;
                    for (int32_t k : _content(c)) {
                        if (_nodes[size_t(k)].is("simpleType")) {
                            if (inline_type >= 0) fail("two simple types in one restriction");
                            inline_type = k;
                        }
                    }
                    if (base && inline_type >= 0) fail("a restriction with both a base and a simpleType");
                    int32_t b = base ? _type_ref(c, ctx, *base) : inline_type >= 0 ? _anonymous(inline_type, ctx, true) : -1;
                    if (b < 0) fail("a restriction without its base");
                    _s.types[size_t(t)].base = b;
                    _raw[size_t(t)].deps.push_back(b);
                } else if (cn.is("list")) {
                    const std::string* item = cn.attr("itemType");
                    int32_t inline_type = -1;
                    for (int32_t k : _content(c)) {
                        if (!_nodes[size_t(k)].is("simpleType") || inline_type >= 0) fail("xs:list holds what is not one xs:simpleType");
                        inline_type = k;
                    }
                    if (item && inline_type >= 0) fail("xs:list with both itemType and a simpleType");
                    int32_t i = item ? _type_ref(c, ctx, *item) : inline_type >= 0 ? _anonymous(inline_type, ctx, true) : -1;
                    if (i < 0) fail("xs:list without its item type");
                    _s.types[size_t(t)].item = i;
                    _raw[size_t(t)].deps.push_back(i);
                } else if (cn.is("union")) {
                    vector<int32_t> members;
                    if (auto m = cn.attr("memberTypes")) {
                        for (auto tok : tokens(*m)) {
                            members.push_back(_type_ref(c, ctx, tok));
                        }
                    }
                    for (int32_t k : _content(c)) {
                        if (!_nodes[size_t(k)].is("simpleType")) fail("xs:union holds xs:" + _nodes[size_t(k)].local);
                        members.push_back(_anonymous(k, ctx, true));
                    }
                    if (members.empty()) fail("xs:union without member types");
                    _s.types[size_t(t)].members = members;
                    for (int32_t m : members) _raw[size_t(t)].deps.push_back(m);
                } else {
                    fail("xs:" + cn.local + " inside xs:simpleType");
                }
            }

            void _complex(int32_t node, int32_t t, int32_t ctx) {
                const SNode& n = _nodes[size_t(node)];
                const SDoc& d = _docs[size_t(n.doc)];
                if (n.attr("name") && n.parent >= 0 && !_nodes[size_t(n.parent)].is("schema") && !_nodes[size_t(n.parent)].is("redefine")) {
                    fail("a local xs:complexType has a name");
                }
                XsdType& type = _s.types[size_t(t)];
                type.final = uint8_t(d.final_default & (DeriveExtension | DeriveRestriction));
                type.block = uint8_t(d.block_default & (DeriveExtension | DeriveRestriction));
                if (auto v = n.attr("final")) type.final = _derivations(*v, DeriveExtension | DeriveRestriction, "final");
                if (auto v = n.attr("block")) type.block = _derivations(*v, DeriveExtension | DeriveRestriction, "block");
                if (auto v = n.attr("abstract")) type.abstract = _boolean(*v, "abstract");
                bool mixed = false;
                if (auto v = n.attr("mixed")) mixed = _boolean(*v, "mixed");
                auto content = _content(node);
                int32_t holder = node;   // the node whose children are the particle and the attributes
                TypeRaw& r = _raw[size_t(t)];
                r.mixed = mixed;
                if (!content.empty() && (_nodes[size_t(content[0])].is("simpleContent") || _nodes[size_t(content[0])].is("complexContent"))) {
                    if (content.size() != 1) fail("xs:complexType holds more beside its " + _nodes[size_t(content[0])].local);
                    int32_t cc = content[0];
                    bool simple = _nodes[size_t(cc)].is("simpleContent");
                    if (!simple) {
                        if (auto v = _nodes[size_t(cc)].attr("mixed")) _raw[size_t(t)].mixed = _boolean(*v, "mixed");
                    }
                    auto inner = _content(cc);
                    if (inner.size() != 1) fail("xs:" + _nodes[size_t(cc)].local + " holds what is not one restriction or extension");
                    int32_t dn = inner[0];
                    const SNode& dv = _nodes[size_t(dn)];
                    if (!dv.is("restriction") && !dv.is("extension")) fail("xs:" + dv.local + " inside xs:" + _nodes[size_t(cc)].local);
                    const std::string* base = dv.attr("base");
                    if (!base) fail("xs:" + dv.local + " without a base");
                    int32_t b = _type_ref(dn, ctx, *base);
                    _s.types[size_t(t)].base = b;
                    _raw[size_t(t)].deps.push_back(b);
                    _raw[size_t(t)].deriv = dn;
                    _raw[size_t(t)].simple_content = simple;
                    _raw[size_t(t)].complex_content = !simple;
                    _raw[size_t(t)].extension = dv.is("extension");
                    _s.types[size_t(t)].derivation = dv.is("extension") ? DeriveExtension : DeriveRestriction;
                    holder = dn;
                    if (simple && dv.is("restriction")) {
                        for (int32_t k : _content(dn)) {
                            if (_nodes[size_t(k)].is("simpleType")) {
                                if (_raw[size_t(t)].inline_simple >= 0) fail("two simple types in one restriction");
                                int32_t it = _anonymous(k, ctx, true);
                                _raw[size_t(t)].inline_simple = it;
                                _raw[size_t(t)].deps.push_back(it);
                            }
                        }
                    }
                } else {
                    _s.types[size_t(t)].base = _s.any_type;
                    _s.types[size_t(t)].derivation = DeriveRestriction;
                    _raw[size_t(t)].complex_content = true;
                }
                // the particle and the attributes
                bool simple_content = _raw[size_t(t)].simple_content;
                bool attributes_began = false;
                for (int32_t k : _content(holder)) {
                    const SNode& kn = _nodes[size_t(k)];
                    if (kn.is("group") || kn.is("all") || kn.is("choice") || kn.is("sequence")) {
                        if (simple_content) fail("a particle in xs:simpleContent");
                        if (attributes_began || _raw[size_t(t)].particle >= 0) fail("xs:" + kn.local + " out of its place in a complex type");
                        int32_t p = _new_particle();
                        _raw[size_t(t)].particle = p;
                        _queue.push_back(Work{Work::Kind::particle, k, p, ctx});
                    } else if (kn.is("attribute") || kn.is("attributeGroup") || kn.is("anyAttribute")) {
                        attributes_began = true;
                    } else if (kn.is("simpleType") && simple_content) {
                    } else if (simple_content && !_raw[size_t(t)].extension && _facet_name(kn.local)) {
                    } else if (kn.is("simpleContent") || kn.is("complexContent")) {
                        fail("xs:" + kn.local + " beside a particle");
                    } else {
                        fail("xs:" + kn.local + " inside a complex type");
                    }
                }
                Uses uses;
                _uses_of(holder, ctx, uses, -1);
                _type_uses.push_back(std::move(uses));
                _raw[size_t(t)].uses = int32_t(_type_uses.size() - 1);
            }

            static bool _facet_name(std::string_view n) noexcept {
                for (const char* f : {"length", "minLength", "maxLength", "pattern", "enumeration", "whiteSpace", "maxInclusive", "maxExclusive", "minInclusive", "minExclusive",
                                      "totalDigits", "fractionDigits"}) {
                    if (n == f) return true;
                }
                return false;
            }

            static bool _boolean(std::string_view v, const char* what) {
                v = trim(v);
                if (v == "true" || v == "1") return true;
                if (v == "false" || v == "0") return false;
                fail(std::string(what) + "=\"" + cut(v) + "\" is not a boolean");
            }

            // The attribute uses, attribute group references and wildcard among a node's children
            void _uses_of(int32_t holder, int32_t ctx, Uses& out, int32_t self_group) {
                for (int32_t k : _content(holder)) {
                    const SNode& kn = _nodes[size_t(k)];
                    if (kn.is("attribute")) {
                        if (out.has_wildcard) fail("xs:attribute after xs:anyAttribute");
                        UseRaw u;
                        u.node = k;
                        if (auto ref = kn.attr("ref")) {
                            if (kn.attr("name") || kn.attr("type") || kn.attr("form")) fail("xs:attribute with ref and name, type or form");
                            u.attribute = _find(_s.global_attributes, ctx, Comp::attribute, k, *ref, "the attribute");
                        } else {
                            int32_t a = _new_attribute();
                            u.attribute = a;
                            _attribute(k, a, ctx, false);
                        }
                        const std::string* use = kn.attr("use");
                        std::string_view uv = use ? trim(*use) : std::string_view("optional");
                        if (uv == "required") {
                            u.required = true;
                        } else if (uv == "prohibited") {
                            u.prohibited = true;
                        } else if (uv != "optional") {
                            fail("use=\"" + cut(uv) + "\" is none of optional, required, prohibited");
                        }
                        const std::string* def = kn.attr("default");
                        const std::string* fix = kn.attr("fixed");
                        if (def && fix) fail("an attribute with both default and fixed");
                        if (def && uv != "optional") fail("an attribute with a default and use=\"" + std::string(uv) + "\"");
                        if (kn.attr("ref")) {
                            // the value constraint of a reference is the use's
                            if (def) u.def = *def;
                            if (fix) u.fixed = *fix;
                        }
                        out.own.push_back(std::move(u));
                    } else if (kn.is("attributeGroup")) {
                        if (out.has_wildcard) fail("xs:attributeGroup after xs:anyAttribute");
                        const std::string* ref = kn.attr("ref");
                        if (!ref) fail("an xs:attributeGroup reference without ref");
                        int32_t g = _find(_s.global_attribute_groups, self_group >= 0 ? _groups[size_t(self_group)].ctx : ctx, Comp::attribute_group, k, *ref, "the attribute group");
                        out.groups.push_back(g);
                    } else if (kn.is("anyAttribute")) {
                        if (out.has_wildcard) fail("two xs:anyAttribute");
                        out.has_wildcard = true;
                        out.wildcard = _wildcard(k);
                    }
                }
            }

            XsdWildcard _wildcard(int32_t node) {
                const SNode& n = _nodes[size_t(node)];
                XsdWildcard w;
                const std::string* ns = n.attr("namespace");
                std::string_view v = ns ? trim(*ns) : std::string_view("##any");
                const std::string& tns = _tns(node);
                if (v == "##any") {
                    w.kind = XsdWildcard::Kind::any;
                } else if (v == "##other") {
                    w.kind = XsdWildcard::Kind::other;
                    w.other = tns;
                } else {
                    w.kind = XsdWildcard::Kind::list;
                    for (auto t : tokens(v)) {
                        std::string u = t == "##targetNamespace" ? tns : t == "##local" ? std::string() : std::string(t);
                        if (t.starts_with("##") && t != "##targetNamespace" && t != "##local") fail("namespace=\"" + cut(v) + "\": '" + cut(t) + "' is no keyword of a wildcard");
                        if (std::find(w.namespaces.begin(), w.namespaces.end(), u) == w.namespaces.end()) w.namespaces.push_back(u);
                    }
                }
                const std::string* pc = n.attr("processContents");
                std::string_view p = pc ? trim(*pc) : std::string_view("strict");
                if (p == "strict") {
                    w.process = XsdWildcard::Process::strict;
                } else if (p == "lax") {
                    w.process = XsdWildcard::Process::lax;
                } else if (p == "skip") {
                    w.process = XsdWildcard::Process::skip;
                } else {
                    fail("processContents=\"" + cut(p) + "\" is none of strict, lax, skip");
                }
                return w;
            }

            void _element(int32_t node, int32_t e, int32_t ctx, bool global) {
                const SNode& n = _nodes[size_t(node)];
                const SDoc& d = _docs[size_t(n.doc)];
                XsdElement& el = _s.elements[size_t(e)];
                if (!global) {
                    std::string name = _name_of(node);
                    bool qualified = d.qualified_elements;
                    if (auto f = n.attr("form")) {
                        std::string_view fv = trim(*f);
                        if (fv != "qualified" && fv != "unqualified") fail("form=\"" + cut(fv) + "\"");
                        qualified = fv == "qualified";
                    }
                    el.name = XsdName{qualified ? _ns(d.tns) : string(), name};
                    if (n.attr("substitutionGroup") || n.attr("abstract") || n.attr("final")) fail("the local element " + name + " has substitutionGroup, abstract or final");
                } else {
                    if (n.attr("ref") || n.attr("minOccurs") || n.attr("maxOccurs") || n.attr("form")) fail("the global element " + el.name.key() + " has ref, minOccurs, maxOccurs or form");
                }
                el.block = uint8_t(d.block_default & (DeriveExtension | DeriveRestriction | DeriveSubstitution));
                if (auto v = n.attr("block")) el.block = _derivations(*v, DeriveExtension | DeriveRestriction | DeriveSubstitution, "block");
                if (global) {
                    el.final = uint8_t(d.final_default & (DeriveExtension | DeriveRestriction));
                    if (auto v = n.attr("final")) el.final = _derivations(*v, DeriveExtension | DeriveRestriction, "final");
                    if (auto v = n.attr("abstract")) el.abstract = _boolean(*v, "abstract");
                }
                if (auto v = n.attr("nillable")) el.nillable = _boolean(*v, "nillable");
                const std::string* def = n.attr("default");
                const std::string* fix = n.attr("fixed");
                if (def && fix) fail("the element " + el.name.key() + " has both default and fixed");
                if (def || fix) {
                    int32_t v = _text(def ? *def : *fix);
                    _s.elements[size_t(e)].value = v;
                    _s.elements[size_t(e)].fixed = fix != nullptr;
                }
                int32_t inline_type = -1;
                bool inline_simple = false;
                for (int32_t k : _content(node)) {
                    const SNode& kn = _nodes[size_t(k)];
                    if (kn.is("simpleType") || kn.is("complexType")) {
                        if (inline_type >= 0) fail("the element " + _s.elements[size_t(e)].name.key() + " has two types");
                        inline_type = k;
                        inline_simple = kn.is("simpleType");
                    } else if (kn.is("unique") || kn.is("key") || kn.is("keyref")) {
                        _identity(k, e);
                    } else {
                        fail("xs:" + kn.local + " inside xs:element");
                    }
                }
                const std::string* type = n.attr("type");
                if (type && inline_type >= 0) fail("the element " + _s.elements[size_t(e)].name.key() + " has both a type attribute and a type of its own");
                if (type) {
                    _s.elements[size_t(e)].type = _type_ref(node, ctx, *type);
                } else if (inline_type >= 0) {
                    int32_t t = _anonymous(inline_type, ctx, inline_simple);
                    _s.elements[size_t(e)].type = t;
                } else {
                    _s.elements[size_t(e)].type = -2;   // the head's, or anyType (_elements_after)
                }
                if (global) {
                    if (auto sg = n.attr("substitutionGroup")) {
                        _s.elements[size_t(e)].head = _find(_s.global_elements, -1, Comp::element, node, *sg, "the substitution group head");
                    }
                }
            }

            void _attribute(int32_t node, int32_t a, int32_t ctx, bool global) {
                const SNode& n = _nodes[size_t(node)];
                const SDoc& d = _docs[size_t(n.doc)];
                XsdAttribute& at = _s.attributes[size_t(a)];
                std::string name = _name_of(node);
                if (name == "xmlns") fail("an attribute named xmlns");
                if (global) {
                    if (n.attr("use") || n.attr("form") || n.attr("ref")) fail("the global attribute " + at.name.key() + " has use, form or ref");
                    if (at.name.ns == XsiNamespace) fail("an attribute declared in the XML Schema instance namespace");
                } else {
                    bool qualified = d.qualified_attributes;
                    if (auto f = n.attr("form")) {
                        std::string_view fv = trim(*f);
                        if (fv != "qualified" && fv != "unqualified") fail("form=\"" + cut(fv) + "\"");
                        qualified = fv == "qualified";
                    }
                    at.name = XsdName{qualified ? _ns(d.tns) : string(), name};
                    if (at.name.ns == XsiNamespace) fail("an attribute declared in the XML Schema instance namespace");
                }
                const std::string* def = n.attr("default");
                const std::string* fix = n.attr("fixed");
                if (def && fix) fail("the attribute " + name + " has both default and fixed");
                if (def || fix) {
                    int32_t v = _text(def ? *def : *fix);
                    _s.attributes[size_t(a)].value = v;
                    _s.attributes[size_t(a)].fixed = fix != nullptr;
                }
                int32_t inline_type = -1;
                for (int32_t k : _content(node)) {
                    if (!_nodes[size_t(k)].is("simpleType") || inline_type >= 0) fail("the attribute " + name + " holds what is not one xs:simpleType");
                    inline_type = k;
                }
                const std::string* type = n.attr("type");
                if (type && inline_type >= 0) fail("the attribute " + name + " has both a type attribute and a type of its own");
                int32_t t = type ? _type_ref(node, ctx, *type) : inline_type >= 0 ? _anonymous(inline_type, ctx, true) : _s.any_simple_type;
                _s.attributes[size_t(a)].type = t;
            }

            std::pair<uint64_t, uint64_t> _occurs(int32_t node) {
                const SNode& n = _nodes[size_t(node)];
                uint64_t min = 1, max = 1;
                auto number = [&](std::string_view v, const char* what) {
                    v = trim(v);
                    if (!v.empty() && v.front() == '+') v.remove_prefix(1);
                    if (v.empty()) fail(std::string(what) + "=\"\"");
                    uint64_t x = 0;
                    for (char c : v) {
                        if (c < '0' || c > '9') fail(std::string(what) + "=\"" + cut(v) + "\" is not a non-negative integer");
                        if (x > (UINT64_MAX - 9) / 10) {
                            x = UINT64_MAX - 1;   // past what a count reaches: as large as one goes
                            continue;
                        }
                        x = x * 10 + uint64_t(c - '0');
                    }
                    return x;
                };
                if (auto v = n.attr("minOccurs")) min = number(*v, "minOccurs");
                if (auto v = n.attr("maxOccurs")) {
                    max = trim(*v) == "unbounded" ? XsdUnbounded : number(*v, "maxOccurs");
                }
                if (min > max) fail("minOccurs " + std::to_string(min) + " is over maxOccurs " + std::to_string(max));
                return {min, max};
            }

            void _particle(int32_t node, int32_t p, int32_t ctx) {
                const SNode& n = _nodes[size_t(node)];
                auto [min, max] = _occurs(node);
                if (n.is("element")) {
                    int32_t e;
                    if (auto ref = n.attr("ref")) {
                        if (n.attr("name") || n.attr("type") || n.attr("nillable") || n.attr("default") || n.attr("fixed") || n.attr("form") || n.attr("block")) {
                            fail("an element reference " + cut(*ref) + " with what only a declaration has");
                        }
                        e = _find(_s.global_elements, -1, Comp::element, node, *ref, "the element");
                    } else {
                        e = _new_element();
                        _element(node, e, ctx, false);
                    }
                    XsdParticle& q = _s.particles[size_t(p)];
                    q.kind = XsdParticle::Kind::element;
                    q.element = e;
                } else if (n.is("any")) {
                    XsdWildcard w = _wildcard(node);
                    _s.wildcards.push_back(std::move(w));
                    XsdParticle& q = _s.particles[size_t(p)];
                    q.kind = XsdParticle::Kind::any;
                    q.wildcard = int32_t(_s.wildcards.size() - 1);
                } else if (n.is("group")) {
                    const std::string* ref = n.attr("ref");
                    if (!ref) fail("a local xs:group without ref");
                    int32_t g = _find(_s.global_groups, ctx, Comp::group, node, *ref, "the model group");
                    XsdParticle& q = _s.particles[size_t(p)];
                    q.kind = XsdParticle::Kind::sequence;
                    q.children.push_back(g);
                } else if (n.is("sequence") || n.is("choice") || n.is("all")) {
                    XsdParticle::Kind kind = n.is("sequence") ? XsdParticle::Kind::sequence : n.is("choice") ? XsdParticle::Kind::choice : XsdParticle::Kind::all;
                    if (kind == XsdParticle::Kind::all && (min > 1 || max != 1)) fail("xs:all with minOccurs " + std::to_string(min) + " and maxOccurs " + std::to_string(max));
                    vector<int32_t> children;
                    for (int32_t k : _content(node)) {
                        const SNode& kn = _nodes[size_t(k)];
                        bool ok = kn.is("element") || (kind != XsdParticle::Kind::all && (kn.is("group") || kn.is("choice") || kn.is("sequence") || kn.is("any")));
                        if (!ok) fail("xs:" + kn.local + " inside xs:" + n.local);
                        if (kind == XsdParticle::Kind::all) {
                            auto [cmin, cmax] = _occurs(k);
                            if (cmin > 1 || cmax > 1) fail("an element of xs:all with maxOccurs over 1");
                        }
                        int32_t c = _new_particle();
                        children.push_back(c);
                        _queue.push_back(Work{Work::Kind::particle, k, c, ctx});
                    }
                    XsdParticle& q = _s.particles[size_t(p)];
                    q.kind = kind;
                    q.children = std::move(children);
                } else {
                    fail("xs:" + n.local + " where a particle is");
                }
                XsdParticle& q = _s.particles[size_t(p)];
                q.min = min;
                q.max = max;
            }

            void _group(int32_t node, int32_t p, int32_t ctx) {
                auto content = _content(node);
                if (content.size() != 1) fail("the model group " + _s.particles[size_t(p)].group.str() + " holds " + std::to_string(content.size()) + " of all, choice and sequence");
                const SNode& n = _nodes[size_t(content[0])];
                if (!n.is("all") && !n.is("choice") && !n.is("sequence")) fail("xs:" + n.local + " inside xs:group");
                if (n.attr("minOccurs") || n.attr("maxOccurs")) fail("minOccurs or maxOccurs on the model group of " + _s.particles[size_t(p)].group.str());
                string name = _s.particles[size_t(p)].group;
                _particle(content[0], p, ctx);
                _s.particles[size_t(p)].group = name;
                _s.particles[size_t(p)].min = 1;
                _s.particles[size_t(p)].max = 1;
            }

            // ---- identity constraints

            XsdPathStep _name_test(int32_t node, std::string_view t, const std::string& xpath) {
                XsdPathStep st;
                if (t == "*") {
                    st.kind = XsdPathStep::Kind::any;
                    return st;
                }
                if (t.size() > 2 && t.ends_with(":*")) {
                    std::string_view prefix = t.substr(0, t.size() - 2);
                    std::string ns;
                    if (!xsd_is_ncname(prefix) || !_lookup(node, prefix, ns) || ns.empty()) fail("'" + cut(xpath) + "': the prefix '" + cut(prefix) + "' is bound to no namespace");
                    st.ns = string(ns);
                    st.kind = XsdPathStep::Kind::ns_any;
                    return st;
                }
                if (!xsd_is_qname(t)) fail("'" + cut(xpath) + "' is no path of XML Schema's XPath subset");
                size_t colon = t.find(':');
                st.kind = XsdPathStep::Kind::name;
                if (colon == std::string_view::npos) {
                    st.local = std::string(t);   // XPath: a name without a prefix is of no namespace
                } else {
                    std::string_view prefix = t.substr(0, colon);
                    std::string ns;
                    if (!_lookup(node, prefix, ns) || ns.empty()) fail("'" + cut(xpath) + "': the prefix '" + cut(prefix) + "' is bound to no namespace");
                    st.ns = string(ns);
                    st.local = std::string(t.substr(colon + 1));
                }
                return st;
            }

            // A selector's or a field's path (Part 1, 3.11.6), alternatives by '|'
            vector<XsdPath> _xpath(int32_t node, bool field) {
                const std::string* x = _nodes[size_t(node)].attr("xpath");
                if (!x) fail("xs:" + _nodes[size_t(node)].local + " without xpath");
                std::string text = *x;
                // the tokens without white space
                std::string compact;
                for (char c : text) {
                    if (!is_ws(c)) compact += c;
                }
                vector<XsdPath> out;
                size_t i = 0;
                while (true) {
                    size_t e = compact.find('|', i);
                    if (e == std::string::npos) e = compact.size();
                    std::string_view alt = std::string_view(compact).substr(i, e - i);
                    XsdPath path;
                    if (alt.starts_with(".//")) {
                        path.descendant = true;
                        alt.remove_prefix(3);
                    }
                    if (alt.empty()) fail("'" + cut(text) + "': an empty path");
                    size_t j = 0;
                    while (j <= alt.size()) {
                        size_t s = alt.find('/', j);
                        if (s == std::string_view::npos) s = alt.size();
                        std::string_view step = alt.substr(j, s - j);
                        bool last = s == alt.size();
                        if (step.empty()) fail("'" + cut(text) + "': an empty step");
                        if (step.starts_with("child::")) step.remove_prefix(7);
                        if (step.front() == '@' || step.starts_with("attribute::")) {
                            if (!field || !last) fail("'" + cut(text) + "': an attribute step where it cannot be");
                            step.remove_prefix(step.front() == '@' ? 1 : 11);
                            path.attribute = true;
                            path.attr = _name_test(node, step, text);
                        } else if (step == ".") {
                        } else {
                            path.steps.push_back(_name_test(node, step, text));
                        }
                        j = s + 1;
                    }
                    out.push_back(std::move(path));
                    if (e == compact.size()) break;
                    i = e + 1;
                }
                return out;
            }

            void _identity(int32_t node, int32_t element) {
                const SNode& n = _nodes[size_t(node)];
                _count();
                XsdIdentity id;
                id.kind = n.is("unique") ? XsdIdentity::Kind::unique : n.is("key") ? XsdIdentity::Kind::key : XsdIdentity::Kind::keyref;
                id.name = XsdName{_ns(_tns(node)), _name_of(node)};
                bool selector = false;
                for (int32_t k : _content(node)) {
                    const SNode& kn = _nodes[size_t(k)];
                    if (kn.is("selector")) {
                        if (selector || !id.fields.empty()) fail("the identity constraint " + id.name.key() + ": its selector out of place");
                        selector = true;
                        id.selector = _xpath(k, false);
                    } else if (kn.is("field")) {
                        if (!selector) fail("the identity constraint " + id.name.key() + ": a field before its selector");
                        id.fields.push_back(_xpath(k, true));
                    } else {
                        fail("xs:" + kn.local + " inside an identity constraint");
                    }
                }
                if (!selector || id.fields.empty()) fail("the identity constraint " + id.name.key() + " lacks its selector or fields");
                std::string key = id.name.key();
                if (_identity_names.count(key)) fail("two identity constraints named " + key);
                _s.identities.push_back(std::move(id));
                int32_t index = int32_t(_s.identities.size() - 1);
                _identity_names[key] = index;
                _s.elements[size_t(element)].identities.push_back(index);
                IdRaw r;
                r.node = node;
                r.element = element;
                if (n.is("keyref")) {
                    const std::string* refer = n.attr("refer");
                    if (!refer) fail("the keyref " + key + " without refer");
                    r.refer = *refer;
                }
                _ids.push_back(std::move(r));
            }

            void _resolve_identities() {
                for (size_t i = 0; i < _ids.size(); ++i) {
                    if (_ids[i].refer.empty()) continue;
                    SName n = _qname(_ids[i].node, _ids[i].refer);
                    auto it = _identity_names.find(n.key());
                    if (it == _identity_names.end()) fail("the keyref " + _s.identities[i].name.key() + " refers to " + n.key() + ", which is no key");
                    const XsdIdentity& target = _s.identities[size_t(it->second)];
                    if (target.kind == XsdIdentity::Kind::keyref) fail("the keyref " + _s.identities[i].name.key() + " refers to the keyref " + n.key());
                    if (target.fields.size() != _s.identities[i].fields.size()) {
                        fail("the keyref " + _s.identities[i].name.key() + " has " + std::to_string(_s.identities[i].fields.size()) + " fields, " + n.key() + " " +
                             std::to_string(target.fields.size()));
                    }
                    _s.identities[i].refer = it->second;
                }
            }

            // ---- attribute groups

            void _attribute_group(int32_t g) {
                if (_groups[size_t(g)].state == 2) return;
                // an iterative walk over the references: (group, next reference)
                std::vector<std::pair<int32_t, size_t>> stack{{g, 0}};
                _groups[size_t(g)].state = 1;
                while (!stack.empty()) {
                    auto& [cur, next] = stack.back();
                    AttrGroup& ag = _groups[size_t(cur)];
                    if (next < ag.raw.groups.size()) {
                        int32_t r = ag.raw.groups[next++];
                        if (_groups[size_t(r)].state == 1) fail("the attribute group " + _groups[size_t(r)].name + " refers to itself");
                        if (_groups[size_t(r)].state == 0) {
                            if (stack.size() > MaxChain) fail("attribute groups nested deeper than " + std::to_string(MaxChain));
                            _groups[size_t(r)].state = 1;
                            stack.emplace_back(r, 0);
                        }
                        continue;
                    }
                    int32_t done = cur;
                    stack.pop_back();
                    _combine(_groups[size_t(done)].raw, _groups[size_t(done)].uses, _groups[size_t(done)].wildcard, "the attribute group " + _groups[size_t(done)].name);
                    _groups[size_t(done)].state = 2;
                }
            }

            // Own uses and those of the groups referred to, the wildcard their
            // intersection (Part 1, 3.6.2 and 3.4.2)
            void _combine(const Uses& raw, std::vector<UseRaw>& uses, std::optional<XsdWildcard>& wildcard, const std::string& what) {
                uses = raw.own;
                std::optional<XsdWildcard> w = raw.wildcard;
                bool first = !raw.has_wildcard;
                for (int32_t r : raw.groups) {
                    const AttrGroup& g = _groups[size_t(r)];
                    if (!_budget.spend(g.uses.size() + 1)) fail("the schema is too large to compile (its work budget)");
                    for (auto& u : g.uses) {
                        // a prohibited attribute in a group is no attribute use
                        // at all (Part 1, 3.2.2): only a type's own one takes
                        // its base's away in a restriction (3.4.2 clause 3.2)
                        if (u.prohibited) continue;
                        bool dup = false;
                        for (auto& v : uses) {
                            if (v.attribute == u.attribute) {
                                dup = true;
                                break;
                            }
                        }
                        if (!dup) uses.push_back(u);
                    }
                    if (g.wildcard) {
                        if (first) {
                            w = g.wildcard;
                            first = false;
                        } else if (w) {
                            w = _intersect(*w, *g.wildcard, what);
                        }
                    }
                }
                wildcard = w;
            }

            static XsdWildcard _intersect(const XsdWildcard& a, const XsdWildcard& b, const std::string& what) {
                using K = XsdWildcard::Kind;
                XsdWildcard out = a;   // the process contents: the first's (the own wildcard's)
                if (a.kind == K::any) {
                    out.kind = b.kind;
                    out.namespaces = b.namespaces;
                    out.other = b.other;
                } else if (b.kind == K::any) {
                } else if (a.kind == K::list && b.kind == K::list) {
                    out.namespaces.clear();
                    for (auto& n : a.namespaces) {
                        if (std::find(b.namespaces.begin(), b.namespaces.end(), n) != b.namespaces.end()) out.namespaces.push_back(n);
                    }
                } else if (a.kind == K::other && b.kind == K::other) {
                    if (a.other != b.other) {
                        if (a.other.empty()) {
                            out.other = b.other;
                        } else if (!b.other.empty()) {
                            fail(what + ": the intersection of its wildcards is not expressible");
                        }
                    }
                } else {
                    const XsdWildcard& o = a.kind == K::other ? a : b;
                    const XsdWildcard& l = a.kind == K::other ? b : a;
                    out.kind = K::list;
                    out.namespaces.clear();
                    for (auto& n : l.namespaces) {
                        if (!n.empty() && n != o.other) out.namespaces.push_back(n);
                    }
                }
                return out;
            }

            static XsdWildcard _union(const XsdWildcard& a, const XsdWildcard& b, const std::string& what) {
                using K = XsdWildcard::Kind;
                XsdWildcard out = b;   // the process contents: the derived type's own
                if (a.kind == K::any || b.kind == K::any) {
                    out.kind = K::any;
                    out.namespaces.clear();
                } else if (a.kind == K::list && b.kind == K::list) {
                    out.namespaces = a.namespaces;
                    for (auto& n : b.namespaces) {
                        if (std::find(out.namespaces.begin(), out.namespaces.end(), n) == out.namespaces.end()) out.namespaces.push_back(n);
                    }
                } else if (a.kind == K::other && b.kind == K::other) {
                    if (a.other != b.other) out.other = string();
                } else {
                    const XsdWildcard& o = a.kind == K::other ? a : b;
                    const XsdWildcard& l = a.kind == K::other ? b : a;
                    bool has_ns = std::find(l.namespaces.begin(), l.namespaces.end(), o.other) != l.namespaces.end();
                    bool has_absent = std::find(l.namespaces.begin(), l.namespaces.end(), std::string()) != l.namespaces.end();
                    out.namespaces.clear();
                    if (o.other.empty()) {
                        if (has_absent) {
                            out.kind = K::any;
                        } else {
                            out.kind = K::other;
                            out.other = string();
                        }
                    } else if (has_ns && has_absent) {
                        out.kind = K::any;
                    } else if (has_ns) {
                        out.kind = K::other;
                        out.other = string();
                    } else if (has_absent) {
                        fail(what + ": the union of its wildcards is not expressible");
                    } else {
                        out.kind = K::other;
                        out.other = o.other;
                    }
                }
                return out;
            }

            // ---- derivations, bases first

            void _derive_all() {
                for (size_t t = 0; t < _s.types.size(); ++t) {
                    if (_raw[t].state != 0) continue;
                    std::vector<std::pair<int32_t, size_t>> stack{{int32_t(t), 0}};
                    _raw[t].state = 1;
                    while (!stack.empty()) {
                        auto& [cur, next] = stack.back();
                        if (next < _raw[size_t(cur)].deps.size()) {
                            int32_t d = _raw[size_t(cur)].deps[next++];
                            if (_raw[size_t(d)].state == 1) fail("the type " + xsd_type_name(_s, d) + " is derived from itself");
                            if (_raw[size_t(d)].state == 0) {
                                if (stack.size() > MaxChain * 4) fail("types derived from each other deeper than " + std::to_string(MaxChain * 4));
                                _raw[size_t(d)].state = 1;
                                stack.emplace_back(d, 0);
                            }
                            continue;
                        }
                        int32_t done = cur;
                        stack.pop_back();
                        if (_s.types[size_t(done)].simple) {
                            _finish_simple(done);
                        } else {
                            _finish_complex(done);
                        }
                        _raw[size_t(done)].state = 2;
                        _s.types[size_t(done)].resolved = true;
                    }
                }
            }

            uint32_t _chain_of(int32_t base) const {
                return base >= 0 ? _raw[size_t(base)].chain + 1 : 0;
            }

            // The context of a value written at a node of a schema document
            struct NodeScope {
                Compiler* c;
                int32_t node;
            };

            XsdContext _context(NodeScope& ns) {
                XsdContext ctx = xsd_context(_set);
                ctx.scope = &ns;
                ctx.lookup = [](const void* scope, std::string_view prefix, std::string& out) {
                    auto* s = static_cast<const NodeScope*>(scope);
                    return s->c->_lookup(s->node, prefix, out);
                };
                return ctx;
            }

            void _finish_simple(int32_t t) {
                TypeRaw& r = _raw[size_t(t)];
                const SNode& dn = _nodes[size_t(r.deriv)];
                XsdType& type = _s.types[size_t(t)];
                std::string name = xsd_type_name(_s, t);
                if (dn.is("restriction")) {
                    int32_t b = type.base;
                    const XsdType& base = _s.types[size_t(b)];
                    if (!base.simple) fail("the simple type " + name + " restricts the complex type " + xsd_type_name(_s, b));
                    if (b == _s.any_simple_type) fail("the simple type " + name + " restricts xs:anySimpleType");
                    if (base.final & DeriveRestriction) fail("the simple type " + name + " restricts " + xsd_type_name(_s, b) + ", final for restriction");
                    _copy_simple(t, b);
                    _s.types[size_t(t)].derivation = DeriveRestriction;
                    _raw[size_t(t)].chain = _chain_of(b);
                    _facets(t, b, r.deriv);
                } else if (dn.is("list")) {
                    int32_t i = type.item;
                    const XsdType& item = _s.types[size_t(i)];
                    if (!item.simple) fail("the list " + name + " has the complex item type " + xsd_type_name(_s, i));
                    if (item.variety == XsdVariety::list) fail("the list " + name + " has a list as its item type");
                    if (item.variety == XsdVariety::union_) {
                        // the item's basic members, a restricted member
                        // union's own members too (it stays a member of the
                        // flattened list, tried as itself), none a list: so a
                        // list's item is never a list, and a value's
                        // validation goes down at most MaxUnionDepth unions,
                        // a list, MaxUnionDepth unions again (xsd_types.cpp).
                        // The members walked are the ones a value's check
                        // tries, at most the union's cost (MaxUnionCost),
                        // each charged to the budget
                        std::vector<int32_t> unions{i};
                        while (!unions.empty()) {
                            const int32_t u = unions.back();
                            unions.pop_back();
                            for (int32_t m : _s.unions[size_t(_s.types[size_t(u)].flat)]) {
                                _charge(1);
                                const XsdType& mt = _s.types[size_t(m)];
                                if (mt.variety == XsdVariety::list) fail("the list " + name + " has an item type with a list among its members");
                                if (mt.variety == XsdVariety::union_) {
                                    unions.push_back(m);
                                }
                            }
                        }
                    }
                    if (item.final & DeriveList) fail("the list " + name + " has the item type " + xsd_type_name(_s, i) + ", final for list");
                    XsdType& tt = _s.types[size_t(t)];
                    tt.base = _s.any_simple_type;
                    tt.variety = XsdVariety::list;
                    tt.prim = _s.types[size_t(i)].prim;
                    tt.special = _s.types[size_t(i)].special;
                    tt.facets = -1;
                    tt.ws = XsdWs::collapse;
                    tt.fixed = FacetWhiteSpace;
                    tt.derivation = DeriveList;
                    _raw[size_t(t)].chain = 1;
                } else {
                    uint32_t depth = 0;
                    for (int32_t m : type.members) {
                        const XsdType& mt = _s.types[size_t(m)];
                        if (!mt.simple) fail("the union " + name + " has the complex member type " + xsd_type_name(_s, m));
                        if (mt.final & DeriveUnion) fail("the union " + name + " has the member type " + xsd_type_name(_s, m) + ", final for union");
                        depth = std::max(depth, _raw[size_t(m)].union_depth);
                    }
                    if (depth + 1 > MaxUnionDepth) fail("unions inside unions deeper than " + std::to_string(MaxUnionDepth));
                    _raw[size_t(t)].union_depth = depth + 1;
                    _flatten(t, name);
                    XsdType& tt = _s.types[size_t(t)];
                    tt.base = _s.any_simple_type;
                    tt.variety = XsdVariety::union_;
                    tt.prim = XsdPrim::any_simple;
                    tt.facets = -1;
                    tt.ws = XsdWs::preserve;
                    tt.fixed = 0;
                    tt.derivation = DeriveUnion;
                    _raw[size_t(t)].chain = 1;
                }
                if (_raw[size_t(t)].chain > MaxChain) fail("the type " + name + " is derived in more than " + std::to_string(MaxChain) + " steps");
            }

            // A union's members flattened (Part 2, 4.1.2.3: a union's value
            // is its first member's that takes the text, a member union's
            // members in its place): a member union without facets of its
            // own opened into its members, each type kept once (a type
            // tried again would refuse again), in order; a restricted union
            // stays a member, tried as itself. Its cost (the checks a value
            // takes) held to MaxUnionCost, the flattened lists all together
            // to the tables' bound
            void _flatten(int32_t t, const std::string& name) {
                vector<int32_t> flat;
                for (int32_t m : _s.types[size_t(t)].members) {
                    const XsdType& mt = _s.types[size_t(m)];
                    if (mt.variety == XsdVariety::union_ && mt.facets < 0) {
                        const vector<int32_t>& inner = _s.unions[size_t(mt.flat)];
                        flat.insert(flat.end(), inner.begin(), inner.end());
                    } else {
                        flat.push_back(m);
                    }
                    _charge(mt.variety == XsdVariety::union_ ? _s.unions[size_t(mt.flat)].size() : 1);
                }
                // each type once, in the order of its first place: sorted by
                // (type, place), the first of each type kept, then by place
                std::vector<std::pair<int32_t, uint32_t>> order;
                order.reserve(flat.size());
                for (uint32_t i = 0; i < flat.size(); ++i) order.emplace_back(flat[i], i);
                std::sort(order.begin(), order.end());
                order.erase(std::unique(order.begin(), order.end(), [](auto& a, auto& b) { return a.first == b.first; }), order.end());
                std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.second < b.second; });
                flat.clear();
                uint64_t cost = 0;
                for (auto& [m, place] : order) {
                    flat.push_back(m);
                    cost += _s.types[size_t(m)].variety == XsdVariety::union_ ? _raw[size_t(m)].union_cost + 1 : 1;
                    cost = std::min<uint64_t>(cost, MaxUnionCost + 1);
                }
                if (cost > MaxUnionCost) {
                    fail("the union " + name + " takes more than " + std::to_string(MaxUnionCost) + " checks of its members a value (unions of restricted unions)");
                }
                _union_entries += flat.size();
                if (_union_entries > _bytes * 2 + 65536) fail("the schema's unions are too large to compile (their members' memory, twice the schema's bytes)");
                _raw[size_t(t)].union_cost = cost;
                _s.unions.push_back(std::move(flat));
                _s.types[size_t(t)].flat = int32_t(_s.unions.size() - 1);
            }

            void _copy_simple(int32_t t, int32_t b) {
                const XsdType& base = _s.types[size_t(b)];
                XsdType& tt = _s.types[size_t(t)];
                tt.variety = base.variety;
                tt.prim = base.prim;
                tt.lexical = base.lexical;
                tt.special = base.special;
                tt.item = base.item;
                tt.members = base.members;
                tt.flat = base.flat;
                tt.facets = base.facets;   // shared until the type adds facets of its own
                tt.ws = base.ws;
                tt.fixed = base.fixed;
                _raw[size_t(t)].union_depth = _raw[size_t(b)].union_depth;
                _raw[size_t(t)].union_cost = _raw[size_t(b)].union_cost;
            }

            // A restriction's facets over its base's (Part 2, 4.3): an entry
            // of its own only when it gives one (else its base's is shared)
            void _facets(int32_t t, int32_t b, int32_t node) {
                std::string name = xsd_type_name(_s, t);
                const XsdType base = _s.types[size_t(b)];
                const XsdFacets none;
                const XsdFacets& bf = base.facets >= 0 ? _s.facets[size_t(base.facets)] : none;
                auto base_bound = [&](int k) -> const XsdValue* {
                    return bf.bounds[k] >= 0 ? &_s.bounds[size_t(bf.bounds[k])].value : nullptr;
                };
                XsdFacets f = bf;
                XsdWs ws = base.ws;
                uint16_t fixed_bits = base.fixed;
                uint32_t allowed = xsd_facets_of(base.prim, base.variety);
                uint32_t seen = 0;
                bool own = false;
                vector<int32_t> patterns;
                vector<string> pattern_texts;
                bool enumeration = false;
                std::vector<XsdValue> values;
                vector<string> texts;
                std::optional<uint64_t> length, min_length, max_length;
                std::optional<uint32_t> total, fraction;
                std::optional<XsdValue> found[4];   // minInclusive, minExclusive, maxInclusive, maxExclusive
                std::string texts_of[4];
                auto bit_of = [](std::string_view f) -> uint32_t {
                    if (f == "length") return FacetLength;
                    if (f == "minLength") return FacetMinLength;
                    if (f == "maxLength") return FacetMaxLength;
                    if (f == "minInclusive") return FacetMinInclusive;
                    if (f == "minExclusive") return FacetMinExclusive;
                    if (f == "maxInclusive") return FacetMaxInclusive;
                    if (f == "maxExclusive") return FacetMaxExclusive;
                    if (f == "totalDigits") return FacetTotalDigits;
                    if (f == "fractionDigits") return FacetFractionDigits;
                    if (f == "whiteSpace") return FacetWhiteSpace;
                    return 0;
                };
                auto count = [&](std::string_view v, const char* what) -> uint64_t {
                    v = trim(v);
                    if (v.empty()) fail(name + ": " + what + "=\"\"");
                    uint64_t x = 0;
                    for (char c : v) {
                        if (c < '0' || c > '9') fail(name + ": " + what + "=\"" + cut(v) + "\" is not a non-negative integer");
                        if (x > (UINT64_MAX - 9) / 10) fail(name + ": " + what + "=\"" + cut(v) + "\" is too large");
                        x = x * 10 + uint64_t(c - '0');
                    }
                    return x;
                };
                // a bound's value: of the base type (its facets but the bounds'
                // own kind, which the checks below compare)
                auto bound = [&](int32_t k, std::string_view v) -> XsdValue {
                    NodeScope sc{this, k};
                    XsdContext ctx = _context(sc);
                    XsdValue out;
                    std::string lexical(trim(v));
                    std::string e = xsd_parse_primitive(base.prim, lexical, ctx, out);
                    if (!e.empty()) fail(name + ": " + e);
                    if (base.lexical == XsdLexical::integer && lexical.find('.') != std::string::npos) fail(name + ": '" + cut(lexical) + "' is not an integer");
                    return out;
                };
                for (int32_t k : _content(node)) {
                    const SNode& kn = _nodes[size_t(k)];
                    // a simple content's restriction holds its simple type and
                    // its attributes beside the facets (Part 1, 3.4.2)
                    if (kn.is("simpleType") || kn.is("attribute") || kn.is("attributeGroup") || kn.is("anyAttribute")) continue;
                    uint32_t bit = bit_of(kn.local);
                    if (!bit && kn.local != "pattern" && kn.local != "enumeration") fail(name + ": xs:" + kn.local + " is no facet");
                    const std::string* value = kn.attr("value");
                    if (!value) fail(name + ": xs:" + kn.local + " without a value");
                    own = true;
                    bool is_fixed = false;
                    if (auto fx = kn.attr("fixed")) is_fixed = _boolean(*fx, "fixed");
                    if (kn.local == "pattern") {
                        pattern_texts.push_back(*value);
                        patterns.push_back(_pattern(*value, name));
                        continue;
                    }
                    if (kn.local == "enumeration") {
                        enumeration = true;
                        NodeScope sc{this, k};
                        XsdContext ctx = _context(sc);
                        uint64_t work = 0;
                        ctx.work = &work;
                        XsdValue v;
                        std::string e = xsd_validate(_s, b, *value, ctx, v);
                        _charge(work);
                        if (!e.empty()) fail(name + ": the enumeration value " + e);
                        values.push_back(std::move(v));
                        texts.push_back(*value);
                        continue;
                    }
                    if (!(allowed & bit)) fail(name + ": the facet " + kn.local + " does not apply to " + xsd_type_name(_s, b));
                    if (seen & bit) fail(name + ": two " + kn.local + " facets");
                    seen |= bit;
                    if ((base.fixed & bit)) {
                        // a fixed facet of the base: the same value only
                        bool same = true;
                        switch (bit) {
                            case FacetLength: same = bf.length == count(*value, "length"); break;
                            case FacetMinLength: same = bf.min_length == count(*value, "minLength"); break;
                            case FacetMaxLength: same = bf.max_length == count(*value, "maxLength"); break;
                            case FacetTotalDigits: same = bf.total_digits == uint32_t(count(*value, "totalDigits")); break;
                            case FacetFractionDigits: same = bf.fraction_digits == uint32_t(count(*value, "fractionDigits")); break;
                            case FacetWhiteSpace: {
                                std::string_view w = trim(*value);
                                XsdWs wv = w == "preserve" ? XsdWs::preserve : w == "replace" ? XsdWs::replace : XsdWs::collapse;
                                same = wv == base.ws;
                                break;
                            }
                            case FacetMinInclusive: same = base_bound(0) && xsd_compare(bound(k, *value), *base_bound(0)) == 0; break;
                            case FacetMinExclusive: same = base_bound(1) && xsd_compare(bound(k, *value), *base_bound(1)) == 0; break;
                            case FacetMaxInclusive: same = base_bound(2) && xsd_compare(bound(k, *value), *base_bound(2)) == 0; break;
                            case FacetMaxExclusive: same = base_bound(3) && xsd_compare(bound(k, *value), *base_bound(3)) == 0; break;
                            default: break;
                        }
                        if (!same) fail(name + ": the facet " + kn.local + " is fixed in " + xsd_type_name(_s, b));
                    }
                    if (is_fixed) fixed_bits |= uint16_t(bit);
                    switch (bit) {
                        case FacetLength: length = count(*value, "length"); break;
                        case FacetMinLength: min_length = count(*value, "minLength"); break;
                        case FacetMaxLength: max_length = count(*value, "maxLength"); break;
                        case FacetTotalDigits: {
                            uint64_t v = count(*value, "totalDigits");
                            if (v == 0 || v > UINT32_MAX) fail(name + ": totalDigits " + std::to_string(v));
                            total = uint32_t(v);
                            break;
                        }
                        case FacetFractionDigits: {
                            uint64_t v = count(*value, "fractionDigits");
                            if (v > UINT32_MAX) fail(name + ": fractionDigits " + std::to_string(v));
                            fraction = uint32_t(v);
                            break;
                        }
                        case FacetWhiteSpace: {
                            std::string_view w = trim(*value);
                            XsdWs wv;
                            if (w == "preserve") {
                                wv = XsdWs::preserve;
                            } else if (w == "replace") {
                                wv = XsdWs::replace;
                            } else if (w == "collapse") {
                                wv = XsdWs::collapse;
                            } else {
                                fail(name + ": whiteSpace=\"" + cut(w) + "\"");
                            }
                            if (int(wv) < int(base.ws)) fail(name + ": whiteSpace " + std::string(w) + " is looser than its base's");
                            ws = wv;
                            break;
                        }
                        case FacetMinInclusive: found[0] = bound(k, *value); texts_of[0] = std::string(trim(*value)); break;
                        case FacetMinExclusive: found[1] = bound(k, *value); texts_of[1] = std::string(trim(*value)); break;
                        case FacetMaxInclusive: found[2] = bound(k, *value); texts_of[2] = std::string(trim(*value)); break;
                        case FacetMaxExclusive: found[3] = bound(k, *value); texts_of[3] = std::string(trim(*value)); break;
                        default: break;
                    }
                }
                XsdType& self = _s.types[size_t(t)];
                self.ws = ws;
                self.fixed = fixed_bits;
                if (!own) {
                    return;   // the base's entry, shared (_copy_simple)
                }
                // Part 2, 4.3: the facets of one step agree with each other and narrow the base's
                if (length && (min_length || max_length)) fail(name + ": length beside minLength or maxLength");
                if (length && (bf.min_length || bf.max_length)) {
                    if ((bf.min_length && *length < *bf.min_length) || (bf.max_length && *length > *bf.max_length)) {
                        fail(name + ": length outside its base's minLength and maxLength");
                    }
                }
                if (length && bf.length && *length != *bf.length) fail(name + ": length other than its base's");
                if ((min_length || max_length) && bf.length) {
                    fail(name + ": minLength or maxLength beside its base's length");
                }
                std::optional<uint64_t> lo = min_length ? min_length : bf.min_length;
                std::optional<uint64_t> hi = max_length ? max_length : bf.max_length;
                if (min_length && bf.min_length && *min_length < *bf.min_length) fail(name + ": minLength under its base's");
                if (max_length && bf.max_length && *max_length > *bf.max_length) fail(name + ": maxLength over its base's");
                if (lo && hi && *lo > *hi) fail(name + ": minLength over maxLength");
                if (total && bf.total_digits && *total > *bf.total_digits) fail(name + ": totalDigits over its base's");
                if (fraction && bf.fraction_digits && *fraction > *bf.fraction_digits) fail(name + ": fractionDigits over its base's");
                {
                    std::optional<uint32_t> td = total ? total : bf.total_digits;
                    std::optional<uint32_t> fd = fraction ? fraction : bf.fraction_digits;
                    if (td && fd && *fd > *td) fail(name + ": fractionDigits over totalDigits");
                }
                if (found[0] && found[1]) fail(name + ": minInclusive beside minExclusive");
                if (found[2] && found[3]) fail(name + ": maxInclusive beside maxExclusive");
                auto less = [](const XsdValue& a, const XsdValue& c) { return xsd_compare(a, c) == -1; };
                auto leq = [](const XsdValue& a, const XsdValue& c) { int r = xsd_compare(a, c); return r == -1 || r == 0; };
                // the new bounds within the base's (Part 2, 4.3.7-4.3.10): each
                // compared with each of the base's as its kind allows
                auto within = [&](const XsdValue& v, uint32_t kind) {
                    bool lower = kind == FacetMinInclusive || kind == FacetMinExclusive;
                    bool inclusive = kind == FacetMinInclusive || kind == FacetMaxInclusive;
                    if (base_bound(0) && !leq(*base_bound(0), v)) return false;
                    if (base_bound(1) && !(lower && !inclusive ? leq(*base_bound(1), v) : less(*base_bound(1), v))) return false;
                    if (base_bound(2) && !leq(v, *base_bound(2))) return false;
                    if (base_bound(3) && !(!lower && !inclusive ? leq(v, *base_bound(3)) : less(v, *base_bound(3)))) return false;
                    return true;
                };
                static constexpr uint32_t Kinds[4] = {FacetMinInclusive, FacetMinExclusive, FacetMaxInclusive, FacetMaxExclusive};
                static constexpr const char* Names[4] = {"minInclusive", "minExclusive", "maxInclusive", "maxExclusive"};
                for (int k = 0; k < 4; ++k) {
                    if (found[k] && !within(*found[k], Kinds[k])) fail(name + ": " + Names[k] + " outside its base's bounds");
                }
                for (int k = 0; k < 4; ++k) {
                    if (!found[k]) continue;
                    _s.bounds.push_back(XsdBound{std::move(*found[k]), std::move(texts_of[k])});
                    f.bounds[k] = int32_t(_s.bounds.size() - 1);
                    f.bounds[k ^ 1] = -1;   // an inclusive bound replaces the base's exclusive one of its side, and the other way
                }
                {
                    const XsdValue* l1 = f.bounds[0] >= 0 ? &_s.bounds[size_t(f.bounds[0])].value : f.bounds[1] >= 0 ? &_s.bounds[size_t(f.bounds[1])].value : nullptr;
                    const XsdValue* h1 = f.bounds[2] >= 0 ? &_s.bounds[size_t(f.bounds[2])].value : f.bounds[3] >= 0 ? &_s.bounds[size_t(f.bounds[3])].value : nullptr;
                    if (l1 && h1) {
                        int c = xsd_compare(*l1, *h1);
                        bool closed = f.bounds[0] >= 0 && f.bounds[2] >= 0;
                        if (c == 1 || c == 2 || (c == 0 && !closed)) fail(name + ": its lower bound is over its upper one");
                    }
                }
                if (length) f.length = length;
                if (min_length) f.min_length = min_length;
                if (max_length) f.max_length = max_length;
                if (total) f.total_digits = total;
                if (fraction) f.fraction_digits = fraction;
                if (!patterns.empty()) {
                    _s.pattern_steps.push_back(XsdPatternStep{std::move(patterns), std::move(pattern_texts), f.patterns});
                    f.patterns = int32_t(_s.pattern_steps.size() - 1);
                }
                if (enumeration) f.enumeration = _enumeration(std::move(texts), values);
                _s.facets.push_back(f);
                _s.types[size_t(t)].facets = int32_t(_s.facets.size() - 1);
            }

            // A pattern facet's value compiled (once per distinct text, found
            // by its text as written before any work): its index. Every
            // translation and compile is charged to the compile's work
            // budget (the bytes and sets it made, the compiler's steps).
            // The patterns' memory (their programs and the translated texts
            // the programs keep) is held to PatternUnitsPerByte units of 16
            // bytes a byte of the documents, never less than
            // PatternUnitsFloor: a pattern's classes may spell out far more
            // than its text (a category is hundreds of ranges)
            int32_t _pattern(const std::string& text, const std::string& type) {
                if (auto it = _pattern_index.find(text); it != _pattern_index.end()) {
                    return it->second;
                }
                size_t budget_units = std::max<size_t>(PatternUnitsFloor, size_t(std::min<uint64_t>(_bytes * PatternUnitsPerByte, uint64_t(1) << 26)));
                size_t left = budget_units > _pattern_units ? budget_units - _pattern_units : 0;
                std::string translated, error;
                uint64_t work = 0;
                size_t max_output = size_t(std::min<uint64_t>({uint64_t(4) << 20, uint64_t(left) * 16, _budget.left()}));
                bool ok = xsd_regex_translate(text, translated, error, 100000, max_output, &work);
                _set.translated += translated.size();
                _charge(work + translated.size());
                if (!ok) {
                    fail(type + ": the pattern '" + cut(text) + "': " + error);
                }
                size_t text_units = (translated.size() + 15) / 16;
                if (text_units > left) fail(type + ": the pattern '" + cut(text) + "' is refused: the schema's patterns are too large");
                left -= text_units;
                txt::detail::RegexCost cost;
                auto re = txt::detail::RegexAccess::compile(string(translated), left, left * 8 + 4096, cost);
                _charge(cost.steps);
                if (!re) {
                    fail(type + ": the pattern '" + cut(text) + "' is refused: " + (cost.over ? std::string("the schema's patterns are too large") : std::string("too large or invalid")));
                }
                _pattern_units += cost.units + text_units;
                _set.patterns.push_back(*re);
                int32_t index = int32_t(_set.patterns.size() - 1);
                _pattern_index[text] = index;
                return index;
            }

            void _finish_complex(int32_t t) {
                // a copy: a simple content's restriction adds a type below,
                // which may move _raw
                const TypeRaw r = _raw[size_t(t)];
                std::string name = xsd_type_name(_s, t);
                int32_t b = _s.types[size_t(t)].base;
                const XsdType base = _s.types[size_t(b)];   // a copy: types are added below
                uint8_t method = r.extension ? DeriveExtension : DeriveRestriction;
                if (base.final & method) fail("the type " + name + " derives from " + xsd_type_name(_s, b) + ", final for " + (r.extension ? "extension" : "restriction"));
                _raw[size_t(t)].chain = _chain_of(b);
                if (_raw[size_t(t)].chain > MaxChain) fail("the type " + name + " is derived in more than " + std::to_string(MaxChain) + " steps");
                std::vector<UseRaw> own;
                std::optional<XsdWildcard> wildcard;
                const Uses& written = _type_uses[size_t(r.uses)];
                _combine(written, own, wildcard, "the type " + name);
                vector<XsdAttributeUse> base_uses = base.simple ? vector<XsdAttributeUse>() : base.attributes;
                int32_t base_wildcard_index = base.simple ? -1 : base.attribute_wildcard;
                std::optional<XsdWildcard> base_wildcard;
                if (base_wildcard_index >= 0) base_wildcard = _s.wildcards[size_t(base_wildcard_index)];
                if (r.simple_content) {
                    if (r.extension) {
                        if (base.simple) {
                            _s.types[size_t(t)].simple_type = b;
                        } else if (base.content == XsdContent::simple) {
                            _s.types[size_t(t)].simple_type = base.simple_type;
                        } else {
                            fail("the type " + name + " extends " + xsd_type_name(_s, b) + " in simpleContent, which has no simple content");
                        }
                    } else {
                        if (base.simple || base.content != XsdContent::simple) {
                            if (!(base.content == XsdContent::mixed && !base.simple && r.inline_simple >= 0)) {
                                fail("the type " + name + " restricts " + xsd_type_name(_s, b) + " in simpleContent, which has no simple content");
                            }
                        }
                        int32_t basis = r.inline_simple >= 0 ? r.inline_simple : base.simple_type;
                        int32_t st = _new_type(XsdName{_s.types[size_t(t)].name.ns, ""}, true);
                        _raw[size_t(st)].state = 2;
                        _copy_simple(st, basis);
                        _s.types[size_t(st)].base = basis;
                        _s.types[size_t(st)].derivation = DeriveRestriction;
                        _s.types[size_t(st)].resolved = true;
                        _raw[size_t(st)].chain = _chain_of(basis);
                        _facets(st, basis, _raw[size_t(t)].deriv);
                        _s.types[size_t(t)].simple_type = st;
                    }
                    _s.types[size_t(t)].content = XsdContent::simple;
                } else {
                    int32_t p = _raw[size_t(t)].particle;
                    bool mixed = _raw[size_t(t)].mixed;
                    bool empty = p < 0 || _empty_particle(p);
                    if (!r.extension) {
                        _s.types[size_t(t)].content = empty ? (mixed ? XsdContent::mixed : XsdContent::empty) : (mixed ? XsdContent::mixed : XsdContent::element_only);
                        _s.types[size_t(t)].particle = empty ? (mixed ? _empty_sequence() : -1) : p;
                        if (!base.simple && base.content == XsdContent::simple && b != _s.any_type) {
                            fail("the type " + name + " restricts " + xsd_type_name(_s, b) + " in complexContent, which has simple content");
                        }
                        if (mixed && !base.simple && base.content != XsdContent::mixed) {
                            fail("the type " + name + " is mixed, its base " + xsd_type_name(_s, b) + " is not");
                        }
                    } else {
                        if (base.simple || base.content == XsdContent::simple) {
                            if (!empty || b == _s.any_simple_type) fail("the type " + name + " extends " + xsd_type_name(_s, b) + " in complexContent, which has simple content");
                            // an extension adding attributes alone to simple content
                            _s.types[size_t(t)].content = XsdContent::simple;
                            _s.types[size_t(t)].simple_type = base.simple ? b : base.simple_type;
                        } else if (empty) {
                            _s.types[size_t(t)].content = base.content;
                            _s.types[size_t(t)].particle = base.particle;
                            if (mixed && base.content == XsdContent::element_only) fail("the type " + name + " is mixed, its base " + xsd_type_name(_s, b) + " is not");
                        } else if (base.content == XsdContent::empty) {
                            _s.types[size_t(t)].content = mixed ? XsdContent::mixed : XsdContent::element_only;
                            _s.types[size_t(t)].particle = p;
                        } else {
                            if ((base.content == XsdContent::mixed) != mixed) fail("the type " + name + " and its base " + xsd_type_name(_s, b) + " differ in mixed");
                            int32_t bp = base.particle;
                            if (_s.particles[size_t(bp)].kind == XsdParticle::Kind::all || _s.particles[size_t(p)].kind == XsdParticle::Kind::all) {
                                if (!_empty_particle(bp)) fail("the type " + name + " extends a content model with xs:all");
                            }
                            int32_t seq = _new_particle();
                            XsdParticle& q = _s.particles[size_t(seq)];
                            q.kind = XsdParticle::Kind::sequence;
                            q.children = {bp, p};
                            _s.types[size_t(t)].content = mixed ? XsdContent::mixed : XsdContent::element_only;
                            _s.types[size_t(t)].particle = seq;
                        }
                    }
                }
                // attributes (Part 1, 3.4.2): an extension adds to its base's, a
                // restriction keeps its base's but those it names again
                vector<XsdAttributeUse> uses;
                auto add = [&](const UseRaw& u) {
                    XsdAttributeUse x;
                    x.attribute = u.attribute;
                    x.required = u.required;
                    x.prohibited = u.prohibited;
                    const XsdAttribute& a = _s.attributes[size_t(u.attribute)];
                    if (u.fixed) {
                        // a fixed declaration's value compared below (_attributes_after)
                        x.value = _text(*u.fixed);
                        x.fixed = true;
                    } else if (u.def) {
                        if (a.fixed) fail("the attribute " + a.name.key() + " is fixed and its use in " + name + " has a default");
                        x.value = _text(*u.def);
                    } else if (a.value >= 0) {
                        x.value = a.value;
                        x.fixed = a.fixed;
                    }
                    return x;
                };
                for (auto& u : own) {
                    const XsdName& un = _s.attributes[size_t(u.attribute)].name;
                    for (auto& v : uses) {
                        if (_s.attributes[size_t(v.attribute)].name == un) fail("the type " + name + " has two attributes " + un.key());
                    }
                    uses.push_back(add(u));
                }
                for (auto& bu : base_uses) {
                    const XsdName& bn = _s.attributes[size_t(bu.attribute)].name;
                    bool named = false;
                    for (auto& v : uses) {
                        if (_s.attributes[size_t(v.attribute)].name == bn) {
                            named = true;
                            if (r.extension) fail("the type " + name + " extends " + xsd_type_name(_s, b) + " and declares its attribute " + bn.key() + " again");
                            if (bu.required && (!v.required || v.prohibited)) fail("the type " + name + " makes the required attribute " + bn.key() + " of its base optional");
                            // a prohibited use is no attribute use (Part 1,
                            // 3.4.2): 3.4.6 clause 2's checks are of the others
                            if (v.prohibited) continue;
                            if (bu.fixed && (!v.fixed || v.value < 0 || bu.value < 0 || _s.texts[size_t(v.value)] != _s.texts[size_t(bu.value)])) {
                                fail("the type " + name + " changes the fixed value of its base's attribute " + bn.key());
                            }
                            if (!_derived(_s.attributes[size_t(v.attribute)].type, _s.attributes[size_t(bu.attribute)].type, 0)) {
                                fail("the type " + name + " gives its base's attribute " + bn.key() + " a type not derived from the base's");
                            }
                        }
                    }
                    if (!named) uses.push_back(bu);
                }
                if (!r.extension && !base.simple) {
                    // a restriction's new attributes are allowed by its base's wildcard
                    for (auto& u : uses) {
                        if (u.prohibited) continue;
                        const XsdName& un = _s.attributes[size_t(u.attribute)].name;
                        bool in_base = false;
                        for (auto& bu : base_uses) {
                            if (_s.attributes[size_t(bu.attribute)].name == un) in_base = true;
                        }
                        if (!in_base && b != _s.any_type && (!base_wildcard || !base_wildcard->allows(un.ns))) {
                            fail("the type " + name + " restricts " + xsd_type_name(_s, b) + " and adds the attribute " + un.key());
                        }
                    }
                }
                // prohibited uses are none in the type
                std::erase_if(uses, [](const XsdAttributeUse& u) { return u.prohibited; });
                int ids = 0;
                for (auto& u : uses) {
                    int32_t at = _s.attributes[size_t(u.attribute)].type;
                    if (_s.types[size_t(at)].special == XsdSpecial::id && _s.types[size_t(at)].variety == XsdVariety::atomic) ++ids;
                }
                if (ids > 1) fail("the type " + name + " has more than one attribute of type ID");
                if (r.extension) {
                    if (base_wildcard && wildcard) {
                        wildcard = _union(*base_wildcard, *wildcard, "the type " + name);
                    } else if (base_wildcard) {
                        wildcard = base_wildcard;
                    }
                } else if (wildcard && base_wildcard && b != _s.any_type) {
                    // a subset of the base's (Part 1, 3.10.6): checked on the namespaces
                    const XsdWildcard& w = *wildcard;
                    const XsdWildcard& bw = *base_wildcard;
                    bool subset = bw.kind == XsdWildcard::Kind::any || (w.kind == XsdWildcard::Kind::list && [&] {
                        for (auto& n : w.namespaces) {
                            if (!bw.allows(n)) return false;
                        }
                        return true;
                    }()) || (w.kind == XsdWildcard::Kind::other && bw.kind == XsdWildcard::Kind::other && (bw.other == w.other || bw.other.empty()));
                    if (!subset) fail("the type " + name + " has an attribute wildcard wider than its base's");
                } else if (wildcard && !base_wildcard && b != _s.any_type) {
                    fail("the type " + name + " has an attribute wildcard, its base " + xsd_type_name(_s, b) + " none");
                }
                _s.types[size_t(t)].attributes = std::move(uses);
                if (wildcard) {
                    // the base's entry where it is the base's, unchanged
                    if (base_wildcard_index >= 0 && r.extension && !written.has_wildcard && _wildcards_of_groups_none(written)) {
                        _s.types[size_t(t)].attribute_wildcard = base_wildcard_index;
                    } else {
                        _s.wildcards.push_back(std::move(*wildcard));
                        _s.types[size_t(t)].attribute_wildcard = int32_t(_s.wildcards.size() - 1);
                    }
                }
            }

            bool _wildcards_of_groups_none(const Uses& u) const {
                for (int32_t g : u.groups) {
                    if (_groups[size_t(g)].wildcard) return false;
                }
                return true;
            }

            int32_t _empty_sequence() {
                int32_t p = _new_particle();
                _s.particles[size_t(p)].kind = XsdParticle::Kind::sequence;
                return p;
            }

            // A particle that matches nothing ever (Part 1, 3.4.2: no particle)
            bool _empty_particle(int32_t p) const {
                const XsdParticle& q = _s.particles[size_t(p)];
                if (q.max == 0) return true;
                if (q.kind == XsdParticle::Kind::element || q.kind == XsdParticle::Kind::any) return false;
                if (q.children.empty()) return q.kind != XsdParticle::Kind::choice || q.min == 0;
                return false;
            }

            // Whether d is t or derived from it (Part 1, 3.14.6 / 3.4.6), none of the
            // methods in `blocked` on the way, the steps to the ur-type too (a
            // head of anyType that blocks restriction refuses a member of
            // xs:int); a union's member counts as derived
            bool _derived(int32_t d, int32_t t, uint8_t blocked) const {
                if (d == t) return true;
                uint32_t steps = 0;
                int32_t cur = d;
                uint8_t methods = 0;
                while (cur != t) {
                    if (cur == _s.any_type || cur < 0 || ++steps > MaxChain * 2) {
                        break;
                    }
                    methods |= _s.types[size_t(cur)].derivation & (DeriveExtension | DeriveRestriction);
                    if (_s.types[size_t(cur)].derivation & (DeriveList | DeriveUnion)) methods |= DeriveRestriction;
                    cur = _s.types[size_t(cur)].base;
                }
                if (cur == t) return !(methods & blocked);
                // a simple type and a union it is a member of
                const XsdType& tt = _s.types[size_t(t)];
                if (tt.simple && tt.variety == XsdVariety::union_) {
                    for (int32_t m : tt.members) {
                        // rules-lint: ok two levels: the call is made for a member that is no union, whose own call reaches no union branch
                        if (m != t && _s.types[size_t(m)].variety != XsdVariety::union_ && _derived(d, m, blocked)) return true;
                    }
                }
                return false;
            }

            // ---- elements: substitution groups and value constraints

            void _substitutions() {
                // the types taken from heads, in head order (iteratively)
                for (size_t e = 0; e < _s.elements.size(); ++e) {
                    if (_s.elements[e].type != -2) continue;
                    std::vector<int32_t> chain;
                    int32_t cur = int32_t(e);
                    while (_s.elements[size_t(cur)].type == -2 && _s.elements[size_t(cur)].head >= 0) {
                        chain.push_back(cur);
                        if (chain.size() > MaxChain) fail("substitution groups nested deeper than " + std::to_string(MaxChain) + " (or in a circle)");
                        cur = _s.elements[size_t(cur)].head;
                    }
                    int32_t t = _s.elements[size_t(cur)].type == -2 ? _s.any_type : _s.elements[size_t(cur)].type;
                    _s.elements[size_t(cur)].type = t;
                    for (int32_t c : chain) _s.elements[size_t(c)].type = t;
                }
                for (size_t e = 0; e < _s.elements.size(); ++e) {
                    XsdElement& el = _s.elements[e];
                    if (el.head < 0) continue;
                    // the heads up the chain: each takes this one
                    int32_t cur = el.head;
                    uint32_t steps = 0;
                    while (cur >= 0) {
                        if (cur == int32_t(e)) fail("the element " + el.name.key() + " is in its own substitution group");
                        if (++steps > MaxChain) fail("substitution groups nested deeper than " + std::to_string(MaxChain));
                        const XsdElement& h = _s.elements[size_t(cur)];
                        if (!_derived(el.type, h.type, h.final)) {
                            fail("the element " + el.name.key() + " is in the substitution group of " + h.name.key() + " with a type not derived from its type (or by a method it makes final)");
                        }
                        if (!_budget.spend()) fail("the schema is too large to compile (its work budget)");
                        _s.elements[size_t(cur)].substitutes.push_back(int32_t(e));
                        cur = _s.elements[size_t(cur)].head;
                    }
                }
                // what may stand for a head where it is used: not abstract, and
                // not by a method the head (or its type) blocks
                for (size_t h = 0; h < _s.elements.size(); ++h) {
                    XsdElement& head = _s.elements[h];
                    if (head.substitutes.empty()) continue;
                    uint8_t blocked = uint8_t((head.block | _s.types[size_t(head.type)].block) & (DeriveExtension | DeriveRestriction));
                    vector<int32_t> allowed;
                    if (!(head.block & DeriveSubstitution)) {
                        for (int32_t m : head.substitutes) {
                            if (!_s.elements[size_t(m)].abstract && _derived(_s.elements[size_t(m)].type, head.type, blocked)) allowed.push_back(m);
                        }
                    }
                    _s.elements[h].substitutes = std::move(allowed);
                }
            }

            void _element_values() {
                for (size_t e = 0; e < _s.elements.size(); ++e) {
                    XsdElement& el = _s.elements[e];
                    if (el.value < 0) continue;
                    int32_t v = _value_constraint(el.type, el.value, "the element " + el.name.key(), true);
                    if (el.fixed) _s.elements[e].fixed_value = v;
                }
            }

            // A default or fixed value valid for its type: its value's index
            // (XsdSchema::values)
            int32_t _value_constraint(int32_t type, int32_t text, const std::string& what, bool element) {
                const XsdType& t = _s.types[size_t(type)];
                const std::string value = _s.texts[size_t(text)].str();
                int32_t simple = t.simple ? type : t.content == XsdContent::simple ? t.simple_type : -1;
                XsdValue v;
                if (simple < 0) {
                    if (!(element && t.content == XsdContent::mixed && _s.particles[size_t(t.particle)].nullable)) {
                        fail(what + " has a value constraint and a type without simple content");
                    }
                    v.prim = XsdPrim::string;
                    v.text = value;
                } else {
                    if (_s.types[size_t(simple)].special == XsdSpecial::id) fail(what + " is of type ID and has a value constraint");
                    XsdContext ctx = xsd_context(_set);
                    uint64_t work = 0;
                    ctx.work = &work;
                    std::string e = xsd_validate(_s, simple, value, ctx, v);
                    _charge(work);
                    if (!e.empty()) fail(what + ": its value constraint " + e);
                }
                _s.values.push_back(std::move(v));
                return int32_t(_s.values.size() - 1);
            }

            // An attribute's value constraint checked once for each
            // (declaration, text): a use a derived type keeps of its base's
            // is the same pair
            int32_t _attribute_value(int32_t attribute, int32_t text) {
                auto it = _fixed_values.find({attribute, text});
                if (it != _fixed_values.end()) return it->second;
                const XsdAttribute& at = _s.attributes[size_t(attribute)];
                int32_t v = _value_constraint(at.type, text, "the attribute " + at.name.key(), false);
                _fixed_values.emplace(std::make_pair(attribute, text), v);
                return v;
            }

            void _attributes_after() {
                for (size_t a = 0; a < _s.attributes.size(); ++a) {
                    if (_s.attributes[a].value < 0) continue;
                    int32_t v = _attribute_value(int32_t(a), _s.attributes[a].value);
                    if (_s.attributes[a].fixed) _s.attributes[a].fixed_value = v;
                }
                for (size_t t = 0; t < _s.types.size(); ++t) {
                    for (auto& u : _s.types[t].attributes) {
                        if (u.value < 0) continue;
                        int32_t v = _attribute_value(u.attribute, u.value);
                        if (u.fixed) {
                            const XsdAttribute& at = _s.attributes[size_t(u.attribute)];
                            if (at.fixed && at.fixed_value >= 0 && xsd_compare(_s.values[size_t(v)], _s.values[size_t(at.fixed_value)]) != 0) {
                                fail("the attribute " + at.name.key() + " is fixed to another value in its use");
                            }
                            u.fixed_value = v;
                        }
                    }
                }
            }

            // ---- names

            int32_t _intern(const XsdName& n) {
                std::string k = n.key();
                auto it = _s.names.find(k);
                if (it != _s.names.end()) return it->second;
                int32_t id = int32_t(_s.name_list.size());
                _s.names.emplace(std::move(k), id);
                _s.name_list.push_back(n);
                return id;
            }

            void _names() {
                for (auto& e : _s.elements) e.name_id = _intern(e.name);
                for (auto& a : _s.attributes) a.name_id = _intern(a.name);
            }

            void _sort_uses() {
                for (auto& t : _s.types) {
                    std::sort(t.attributes.begin(), t.attributes.end(), [&](const XsdAttributeUse& a, const XsdAttributeUse& b) {
                        return _s.attributes[size_t(a.attribute)].name_id < _s.attributes[size_t(b.attribute)].name_id;
                    });
                }
            }
        };
    }

    std::string xsd_compile(const std::vector<XsdSource>& given, const schema_options& o, XsdSet& out) {
        try {
            Compiler c(o, out);
            c.run(given);
            return {};
        } catch (const Fault& f) {
            return f.what;
        }
    }

    XsdContext xsd_context(const XsdSet& set) {
        XsdContext c;
        c.patterns = &set.patterns;
        c.match = [](const void* patterns, int32_t p, std::string_view text) {
            auto& v = *static_cast<const sgcl::vector<txt::regex>*>(patterns);
            return v[size_t(p)].full_match(text);
        };
        return c;
    }
}
