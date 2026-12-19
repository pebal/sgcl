//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Avro schemas (Apache Avro 1.12 specification, "Schema Declaration",
// "Names", "Logical Types", "Parsing Canonical Form for Schemas", "Schema
// Fingerprints"): the JSON read into a graph of nodes by an explicit stack,
// in the order the spec defines names (a name is defined before it is used,
// depth first), the canonical form written by another
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/avro_schema.h>
#include <src/encoding/detail/kind_values.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        struct Fail {
            std::string why;
        };

        bool valid_name(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            for (size_t i = 0; i < s.size(); ++i) {
                char c = s[i];
                bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
                if (!(letter || (i > 0 && c >= '0' && c <= '9'))) {
                    return false;
                }
            }
            return true;
        }

        // A full name's parts each a name
        bool valid_full_name(std::string_view s) noexcept {
            size_t start = 0;
            for (;;) {
                size_t dot = s.find('.', start);
                if (!valid_name(s.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start))) {
                    return false;
                }
                if (dot == std::string_view::npos) {
                    return true;
                }
                start = dot + 1;
            }
        }

        const char* primitive_name(AvroType t) noexcept {
            switch (t) {
                case AvroType::null: return "null";
                case AvroType::boolean: return "boolean";
                case AvroType::int_: return "int";
                case AvroType::long_: return "long";
                case AvroType::float_: return "float";
                case AvroType::double_: return "double";
                case AvroType::bytes: return "bytes";
                case AvroType::string: return "string";
                default: return nullptr;
            }
        }

        bool primitive_of(std::string_view s, AvroType& t) noexcept {
            static const std::pair<const char*, AvroType> list[] = {{"null", AvroType::null}, {"boolean", AvroType::boolean}, {"int", AvroType::int_},
                                                                    {"long", AvroType::long_}, {"float", AvroType::float_}, {"double", AvroType::double_},
                                                                    {"bytes", AvroType::bytes}, {"string", AvroType::string}};
            for (auto& [name, type] : list) {
                if (s == name) {
                    t = type;
                    return true;
                }
            }
            return false;
        }

        // A name in a namespace: as it is when it holds a dot, else the namespace's
        std::string full(std::string_view name, std::string_view ns) {
            if (name.find('.') != std::string_view::npos || ns.empty()) {
                return std::string(name);
            }
            return std::string(ns) + "." + std::string(name);
        }

        std::string ns_of(std::string_view fullname) {
            size_t dot = fullname.rfind('.');
            return dot == std::string_view::npos ? std::string() : std::string(fullname.substr(0, dot));
        }

        std::string str(const json& j) {
            auto s = encoding::detail::string_of(j);
            return s ? std::string(s->as_string_view()) : std::string();
        }

        // A string of the parsed JSON, the node keeps as it is (its object
        // shared, nothing copied); empty for a value that is no string
        string shared(const json& j) {
            return encoding::detail::string_or(j);
        }

        // Where a type parsed goes: the root, a field's type, a child
        struct Slot {
            uint32_t node = UINT32_MAX;   // UINT32_MAX: the root
            uint32_t index = 0;
            bool field = false;
        };

        struct Task {
            json value;
            std::string ns;
            Slot slot;
        };

        class Parser {
        public:
            explicit Parser(AvroSchemaData& d) noexcept
            : _d(d) {
            }

            void run(const json& top) {
                vector<Task> stack;   // a managed vector: a task holds a json
                stack.push_back(Task{top, std::string(), Slot{}});
                while (!stack.empty()) {
                    Task t = std::move(stack.back());
                    stack.pop_back();
                    uint32_t node = _type(t, stack);
                    _place(t.slot, node);
                }
                _min_sizes();
                _alias_index();
            }

        private:
            void _place(const Slot& s, uint32_t node) {
                if (s.node == UINT32_MAX) {
                    _d.root = node;
                } else if (s.field) {
                    _d.nodes[s.node].fields[s.index].type = node;
                } else {
                    _d.nodes[s.node].children[s.index] = node;
                }
            }

            uint32_t _add(AvroNode n) {
                if (_d.nodes.size() >= (size_t(1) << 20)) {
                    throw Fail{"more than 2^20 types"};
                }
                _d.nodes.push_back(std::move(n));
                return uint32_t(_d.nodes.size() - 1);
            }

            uint32_t _primitive(AvroType t) {
                if (_primitives[size_t(t)] == UINT32_MAX) {
                    AvroNode n;
                    n.type = t;
                    _primitives[size_t(t)] = _add(std::move(n));
                }
                return _primitives[size_t(t)];
            }

            void _define(const std::string& name, uint32_t node) {
                if (!valid_full_name(name)) {
                    throw Fail{"an invalid name: \"" + name.substr(0, 64) + "\""};
                }
                if (!_names.emplace(name, node).second) {
                    throw Fail{"a name defined twice: " + name.substr(0, 64)};
                }
            }

            uint32_t _reference(std::string_view name, const std::string& ns) {
                AvroType p;
                if (primitive_of(name, p)) {
                    return _primitive(p);
                }
                auto it = _names.find(full(name, ns));
                if (it == _names.end() && name.find('.') == std::string_view::npos) {
                    it = _names.find(std::string(name));   // a name of the null namespace
                }
                if (it == _names.end()) {
                    throw Fail{"an undefined name: \"" + std::string(name.substr(0, 64)) + "\""};
                }
                return it->second;
            }

            void _logical(AvroNode& n, const json& j) {
                auto lt = str(j["logicalType"]);
                if (lt.empty()) {
                    return;
                }
                // a logical type on the wrong type, or invalid, is ignored: the type stays (spec, "Logical Types")
                if (lt == "decimal" && (n.type == AvroType::bytes || n.type == AvroType::fixed)) {
                    // a precision or scale past 2^31 - 1 refused: the spec bounds neither, the nodes keep them as int32
                    for (const char* key : {"precision", "scale"}) {
                        auto d = encoding::detail::number_double(j[key]);
                        if (d && *d > double(INT32_MAX)) {
                            throw Fail{std::string("a decimal's ") + key + " past 2^31 - 1"};
                        }
                    }
                    // a scale given that is no integer (2.5, "2") makes the decimal invalid, as a scale past the precision
                    auto p = encoding::detail::number_int(j["precision"]);
                    auto s = j["scale"].is_null() ? optional<int64_t>(0) : encoding::detail::number_int(j["scale"]);
                    if (p && s && *p > 0 && *s >= 0 && *s <= *p && (n.type != AvroType::fixed || double(*p) <= std::floor(std::log10(2.0) * (8.0 * n.size - 1)))) {
                        n.logical = AvroLogical::decimal;
                        n.precision = int32_t(*p);
                        n.scale = int32_t(*s);
                    }
                } else if (lt == "uuid" && (n.type == AvroType::string || (n.type == AvroType::fixed && n.size == 16))) {
                    n.logical = AvroLogical::uuid;
                } else if (lt == "date" && n.type == AvroType::int_) {
                    n.logical = AvroLogical::date;
                } else if (lt == "time-millis" && n.type == AvroType::int_) {
                    n.logical = AvroLogical::time_millis;
                } else if (n.type == AvroType::long_) {
                    if (lt == "time-micros") n.logical = AvroLogical::time_micros;
                    else if (lt == "timestamp-millis") n.logical = AvroLogical::timestamp_millis;
                    else if (lt == "timestamp-micros") n.logical = AvroLogical::timestamp_micros;
                    else if (lt == "timestamp-nanos") n.logical = AvroLogical::timestamp_nanos;
                    else if (lt == "local-timestamp-millis") n.logical = AvroLogical::local_timestamp_millis;
                    else if (lt == "local-timestamp-micros") n.logical = AvroLogical::local_timestamp_micros;
                    else if (lt == "local-timestamp-nanos") n.logical = AvroLogical::local_timestamp_nanos;
                } else if (lt == "duration" && n.type == AvroType::fixed && n.size == 12) {
                    n.logical = AvroLogical::duration;
                }
            }

            vector<string> _aliases(const json& j, const std::string& ns) {
                vector<string> out;
                const json& a = j["aliases"];
                if (a.is_null()) {
                    return out;
                }
                if (!a.is_array()) {
                    throw Fail{"aliases that are no array"};
                }
                for (const auto& x : a.elements()) {
                    if (!x.is_string()) {
                        throw Fail{"an alias that is no string"};
                    }
                    const std::string alias = str(x);
                    std::string f = full(alias, ns);
                    out.push_back(f.size() == alias.size() ? shared(x) : string(f));   // full() kept the alias: its string
                }
                return out;
            }

            // Whether the keys of a list are all different, by a sort of their
            // indexes (n log n, DESIGN 548 (c)); the sorted indexes kept in
            // order past AvroScan keys, for the lookups (avro_symbol, avro_field)
            template<class List, class Key>
            static bool _index(vector<uint32_t>& order, const List& list, Key key) {
                std::vector<uint32_t> sorted(list.size());
                for (size_t i = 0; i < list.size(); ++i) {
                    sorted[i] = uint32_t(i);
                }
                std::sort(sorted.begin(), sorted.end(), [&](uint32_t a, uint32_t b) { return key(list[a]) < key(list[b]); });
                if (std::adjacent_find(sorted.begin(), sorted.end(), [&](uint32_t a, uint32_t b) { return key(list[a]) == key(list[b]); }) != sorted.end()) {
                    return false;
                }
                if (list.size() > AvroScan) {
                    order.assign(sorted.begin(), sorted.end());
                }
                return true;
            }

            // The node of one type's JSON; its children pushed to be parsed after it
            uint32_t _type(const Task& t, vector<Task>& stack) {
                // {"type": {...}} or {"type": [...]}: the inner type itself,
                // unwrapped by a loop (the text chooses how many levels: a
                // call a level took 2.1 KB of stack, 255 levels 547 KB)
                const json* top = &t.value;
                while (top->is_object() && !(*top)["type"].is_string() && ((*top)["type"].is_object() || (*top)["type"].is_array())) {
                    top = &(*top)["type"];
                }
                const json& j = *top;
                if (j.is_string()) {
                    return _reference(str(j), t.ns);
                }
                if (j.is_array()) {
                    AvroNode n;
                    n.type = AvroType::union_;
                    n.children.assign(j.size(), 0);
                    uint32_t id = _add(std::move(n));
                    for (size_t i = j.size(); i-- > 0;) {
                        if (j[i].is_array()) {
                            throw Fail{"a union directly inside a union"};
                        }
                        stack.push_back(Task{j[i], t.ns, Slot{id, uint32_t(i), false}});
                    }
                    _unions.push_back(id);
                    return id;
                }
                if (!j.is_object()) {
                    throw Fail{"a type that is no string, object or array"};
                }
                std::string type = str(j["type"]);
                if (type.empty()) {
                    throw Fail{"a type object without its type"};
                }
                AvroType p;
                if (primitive_of(type, p)) {
                    if (j["logicalType"].is_null()) {
                        return _primitive(p);
                    }
                    AvroNode n;
                    n.type = p;
                    _logical(n, j);
                    return _add(std::move(n));
                }
                if (type == "record" || type == "error" || type == "enum" || type == "fixed") {
                    std::string name = str(j["name"]);
                    if (name.empty()) {
                        throw Fail{"a " + type + " without its name"};
                    }
                    std::string space = j["namespace"].is_string() ? str(j["namespace"]) : t.ns;
                    std::string fullname = full(name, space);
                    AvroNode n;
                    n.name = fullname.size() == name.size() ? shared(j["name"]) : string(fullname);   // full() kept the name: its string
                    std::string inner_ns = ns_of(fullname);
                    n.aliases = _aliases(j, inner_ns);
                    if (type == "fixed") {
                        n.type = AvroType::fixed;
                        auto size = encoding::detail::number_int(j["size"]);
                        if (!size || *size < 0 || *size > (int64_t(1) << 28)) {
                            throw Fail{"a fixed's size that is no count of bytes"};
                        }
                        n.size = uint32_t(*size);
                        _logical(n, j);
                        uint32_t id = _add(std::move(n));
                        _define(fullname, id);
                        return id;
                    }
                    if (type == "enum") {
                        n.type = AvroType::enum_;
                        const json& symbols = j["symbols"];
                        if (!symbols.is_array()) {
                            throw Fail{"an enum without its symbols"};
                        }
                        for (const auto& s : symbols.elements()) {
                            string sym = shared(s);
                            if (!valid_name(sym)) {
                                throw Fail{"an invalid enum symbol"};
                            }
                            n.symbols.push_back(sym);
                        }
                        if (!_index(n.order, n.symbols, [](const string& x) -> const string& { return x; })) {
                            throw Fail{"an enum symbol given twice"};
                        }
                        if (j["default"].is_string()) {
                            n.enum_default = shared(j["default"]);
                            n.has_enum_default = avro_symbol(n, n.enum_default) >= 0;
                            if (!n.has_enum_default) {
                                throw Fail{"an enum's default that is none of its symbols"};
                            }
                        }
                        uint32_t id = _add(std::move(n));
                        _define(fullname, id);
                        return id;
                    }
                    n.type = AvroType::record;
                    const json& fields = j["fields"];
                    if (!fields.is_array()) {
                        throw Fail{"a record without its fields"};
                    }
                    size_t aliases = 0;
                    size_t defaults = defaults_.size();
                    for (const auto& f : fields.elements()) {
                        AvroField field;
                        field.name = shared(f["name"]);
                        if (!valid_name(field.name)) {
                            throw Fail{"an invalid field name"};
                        }
                        for (const auto& a : f["aliases"].elements()) {
                            field.aliases.push_back(shared(a));
                        }
                        aliases += field.aliases.size();
                        // a member "default" with any value, null too: encoded once
                        // the types are known (avro_encode_defaults)
                        for (const auto& m : f.members()) {
                            if (m.key.as_string_view() == "default") {
                                field.has_default = true;
                                defaults_.push_back(AvroDefault{0, uint32_t(n.fields.size())});
                                values_.push_back(m.value);
                                break;   // a parsed object's keys are all different
                            }
                        }
                        n.fields.push_back(std::move(field));
                    }
                    if (!_index(n.order, n.fields, [](const AvroField& f) -> const string& { return f.name; })) {
                        throw Fail{"a field name given twice"};
                    }
                    if (aliases > AvroScan) {
                        // the first field of an alias found by a binary search (schema resolution)
                        n.alias_order.reserve(aliases);
                        for (size_t i = 0; i < n.fields.size(); ++i) {
                            for (size_t a = 0; a < n.fields[i].aliases.size(); ++a) {
                                n.alias_order.push_back(AvroAlias{uint32_t(i), uint32_t(a)});
                            }
                        }
                        const auto& fs = n.fields;
                        std::sort(n.alias_order.begin(), n.alias_order.end(), [&](const AvroAlias& x, const AvroAlias& y) {
                            int c = fs[x.field].aliases[x.alias].compare(fs[y.field].aliases[y.alias]);
                            return c < 0 || (c == 0 && x.field < y.field);
                        });
                    }
                    uint32_t id = _add(std::move(n));
                    for (size_t i = defaults; i < defaults_.size(); ++i) {
                        defaults_[i].node = id;
                    }
                    _define(fullname, id);   // before its fields: a field may name its own record
                    for (size_t i = fields.size(); i-- > 0;) {
                        if (fields[i]["type"].is_null() && !fields[i].is_object()) {
                            throw Fail{"a field without its type"};
                        }
                        stack.push_back(Task{fields[i]["type"], inner_ns, Slot{id, uint32_t(i), true}});
                    }
                    for (size_t i = 0; i < fields.size(); ++i) {
                        bool has_type = false;
                        for (const auto& m : fields[i].members()) {
                            has_type = has_type || m.key.as_string_view() == "type";
                        }
                        if (!has_type) {
                            throw Fail{"a field without its type"};
                        }
                    }
                    return id;
                }
                if (type == "array" || type == "map") {
                    const json& inner = j[type == "array" ? "items" : "values"];
                    bool present = false;
                    for (const auto& m : j.members()) {
                        present = present || m.key.as_string_view() == (type == "array" ? "items" : "values");
                    }
                    if (!present) {
                        throw Fail{"an " + type + " without its " + (type == "array" ? "items" : "values")};
                    }
                    AvroNode n;
                    n.type = type == "array" ? AvroType::array : AvroType::map;
                    n.children.assign(1, 0);
                    uint32_t id = _add(std::move(n));
                    stack.push_back(Task{inner, t.ns, Slot{id, 0, false}});
                    return id;
                }
                return _reference(type, t.ns);
            }

            // A union's branches checked; the least bytes and the walk of a datum
            // of each node (AvroNode::min_size, walk), exact, by one pass
            void _min_sizes() {
                std::vector<uint32_t> sorted;
                for (auto& u : _unions) {
                    // a union's branches: no two of one unnamed kind, no two of one name
                    // (their indexes sorted by the name, then compared side by side: n log n,
                    // DESIGN 548 (c)); past AvroScan the sort kept, and resolution's (_branches)
                    auto& n = _d.nodes[u];
                    sorted.resize(n.children.size());
                    for (size_t i = 0; i < n.children.size(); ++i) {
                        if (_d.nodes[n.children[i]].type == AvroType::union_) {
                            throw Fail{"a union directly inside a union"};
                        }
                        sorted[i] = uint32_t(i);
                    }
                    auto key = [&](uint32_t i) { return avro_branch_key(_d.nodes[n.children[i]]); };
                    std::sort(sorted.begin(), sorted.end(), [&](uint32_t a, uint32_t b) { return key(a) < key(b); });
                    auto twice = std::adjacent_find(sorted.begin(), sorted.end(), [&](uint32_t a, uint32_t b) { return key(a) == key(b); });
                    if (twice != sorted.end()) {
                        throw Fail{"a union with two branches of one type: " + std::string(key(*twice).substr(0, 64))};
                    }
                    if (n.children.size() > AvroScan) {
                        _branches(n, std::move(sorted));
                        sorted = std::vector<uint32_t>();
                    }
                }
                // the fewest bytes and the walk of each type, by one post-order
                // pass over the edges from a record to its fields' types (an
                // explicit stack: the text chooses the depth); only records add
                // their fields up, any other type takes its own (a union, an
                // array, a map 1 byte at least and a walk of 1). A record met
                // again while still open holds itself through records alone: it
                // has no finite datum, its walk saturated and its size 2^32
                constexpr uint64_t SizeCap = uint64_t(1) << 32;
                for (auto& n : _d.nodes) {
                    n.walk = 1;
                    switch (n.type) {
                        case AvroType::null: case AvroType::record: n.min_size = 0; break;
                        case AvroType::float_: n.min_size = 4; break;
                        case AvroType::double_: n.min_size = 8; break;
                        case AvroType::fixed: n.min_size = n.size; break;
                        default: n.min_size = 1; break;
                    }
                }
                std::vector<uint8_t> state(_d.nodes.size(), 0);   // 1 open (on the stack), 2 done
                std::vector<std::pair<uint32_t, uint32_t>> stack;   // a record and its next field
                for (size_t r = 0; r < _d.nodes.size(); ++r) {
                    if (_d.nodes[r].type != AvroType::record || state[r]) {
                        continue;
                    }
                    state[r] = 1;
                    stack.push_back({uint32_t(r), 0});
                    while (!stack.empty()) {
                        const uint32_t k = stack.back().first;
                        const uint32_t i = stack.back().second;
                        AvroNode& n = _d.nodes[k];
                        if (i < n.fields.size()) {
                            ++stack.back().second;
                            const uint32_t t = n.fields[i].type;
                            if (_d.nodes[t].type == AvroType::record && !state[t]) {
                                state[t] = 1;
                                stack.push_back({t, 0});
                            }
                            continue;
                        }
                        uint64_t w = 1, m = 0;
                        for (const auto& f : n.fields) {
                            const AvroNode& c = _d.nodes[f.type];
                            if (c.type == AvroType::record && state[f.type] == 1) {
                                w = UINT64_MAX;   // a cycle of records
                                m = SizeCap;
                                continue;
                            }
                            w = c.walk > UINT64_MAX - w ? UINT64_MAX : w + c.walk;
                            m = std::min(m + c.min_size, SizeCap);
                        }
                        n.walk = w;
                        n.min_size = m;
                        state[k] = 2;
                        stack.pop_back();
                    }
                }
            }

            // A union's index past AvroScan branches (AvroUnionIndex): by_name
            // the sort of the check for two of one name
            void _branches(AvroNode& n, std::vector<uint32_t> by_name) {
                auto x = make_tracked<AvroUnionIndex>();
                std::fill(std::begin(x->first), std::end(x->first), UINT32_MAX);
                for (size_t i = n.children.size(); i-- > 0;) {
                    const AvroNode& b = _d.nodes[n.children[i]];
                    x->first[size_t(b.type)] = uint32_t(i);
                    if (b.type == AvroType::fixed && b.logical == AvroLogical::decimal) {
                        x->first_decimal_fixed = uint32_t(i);
                    }
                }
                x->by_match.assign(by_name.begin(), by_name.end());
                auto less = [&](uint32_t a, uint32_t b) {
                    const AvroNode& p = _d.nodes[n.children[a]];
                    const AvroNode& q = _d.nodes[n.children[b]];
                    if (p.type != q.type) {
                        return p.type < q.type;
                    }
                    int c = avro_unqualified(p.name).compare(avro_unqualified(q.name));
                    if (c) {
                        return c < 0;
                    }
                    uint32_t ps = p.type == AvroType::fixed ? p.size : 0, qs = q.type == AvroType::fixed ? q.size : 0;
                    return ps != qs ? ps < qs : a < b;
                };
                std::sort(x->by_match.begin(), x->by_match.end(), less);
                x->by_name.assign(by_name.begin(), by_name.end());
                n.branches = tracked_ptr<const AvroUnionIndex>(std::move(x));
            }

            // Every named type's aliases by their unqualified names (AvroSchemaData::aliases)
            void _alias_index() {
                size_t count = 0;
                for (const auto& n : _d.nodes) {
                    count += n.aliases.size();
                }
                _d.aliases.reserve(count);
                for (size_t i = 0; i < _d.nodes.size(); ++i) {
                    for (size_t a = 0; a < _d.nodes[i].aliases.size(); ++a) {
                        _d.aliases.push_back(AvroAlias{uint32_t(i), uint32_t(a)});
                    }
                }
                const auto& ns = _d.nodes;
                std::sort(_d.aliases.begin(), _d.aliases.end(), [&](const AvroAlias& x, const AvroAlias& y) {
                    int c = avro_unqualified(ns[x.field].aliases[x.alias]).compare(avro_unqualified(ns[y.field].aliases[y.alias]));
                    return c < 0 || (c == 0 && (x.field < y.field || (x.field == y.field && x.alias < y.alias)));
                });
            }

        public:
            std::vector<AvroDefault> defaults_;   // every field's default, in the order of the text
            vector<json> values_;                  // their JSON (a managed vector: a json holds a tracked word)

        private:
            AvroSchemaData& _d;
            std::map<std::string, uint32_t> _names;
            uint32_t _primitives[8] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
            std::vector<uint32_t> _unions;
        };

        // The canonical form, by an explicit stack of what is left to write
        std::string canonical_of(const AvroSchemaData& d) {
            struct Step {
                uint32_t node;
                const char* text;   // a piece of JSON to write, or nullptr for the node
                std::string owned;
            };
            std::string out;
            std::vector<bool> written(d.nodes.size(), false);
            std::vector<Step> stack;
            stack.push_back({d.root, nullptr, {}});
            auto quoted = [](std::string_view s) { return "\"" + std::string(s) + "\""; };
            while (!stack.empty()) {
                Step s = std::move(stack.back());
                stack.pop_back();
                if (s.text || !s.owned.empty()) {
                    out += s.text ? std::string(s.text) : s.owned;
                    continue;
                }
                const AvroNode& n = d.nodes[s.node];
                if (const char* p = primitive_name(n.type)) {
                    out += "\"" + std::string(p) + "\"";
                    continue;
                }
                if (!n.name.empty()) {
                    if (written[s.node]) {
                        out += quoted(n.name);
                        continue;
                    }
                    written[s.node] = true;
                }
                switch (n.type) {
                    case AvroType::record: {
                        out += "{\"name\":" + quoted(n.name) + ",\"type\":\"record\",\"fields\":[";
                        std::vector<Step> rest;
                        for (size_t i = 0; i < n.fields.size(); ++i) {
                            rest.push_back({0, nullptr, std::string(i ? "," : "") + "{\"name\":" + quoted(n.fields[i].name) + ",\"type\":"});
                            rest.push_back({n.fields[i].type, nullptr, {}});
                            rest.push_back({0, "}", {}});
                        }
                        rest.push_back({0, "]}", {}});
                        for (size_t i = rest.size(); i-- > 0;) {
                            stack.push_back(std::move(rest[i]));
                        }
                        break;
                    }
                    case AvroType::enum_: {
                        out += "{\"name\":" + quoted(n.name) + ",\"type\":\"enum\",\"symbols\":[";
                        for (size_t i = 0; i < n.symbols.size(); ++i) {
                            out += (i ? "," : "") + quoted(n.symbols[i]);
                        }
                        out += "]}";
                        break;
                    }
                    case AvroType::fixed:
                        out += "{\"name\":" + quoted(n.name) + ",\"type\":\"fixed\",\"size\":" + std::to_string(n.size) + "}";
                        break;
                    case AvroType::array:
                    case AvroType::map:
                        out += n.type == AvroType::array ? "{\"type\":\"array\",\"items\":" : "{\"type\":\"map\",\"values\":";
                        stack.push_back({0, "}", {}});
                        stack.push_back({n.children[0], nullptr, {}});
                        break;
                    case AvroType::union_: {
                        out += "[";
                        stack.push_back({0, "]", {}});
                        for (size_t i = n.children.size(); i-- > 0;) {
                            stack.push_back({n.children[i], nullptr, {}});
                            if (i) {
                                stack.push_back({0, ",", {}});
                            }
                        }
                        break;
                    }
                    default:
                        break;
                }
            }
            return out;
        }

        struct CrcTable {
            uint64_t t[256];

            CrcTable() noexcept {
                const uint64_t Empty = 0xc15d213aa4d7a795ull;
                for (int i = 0; i < 256; ++i) {
                    uint64_t fp = uint64_t(i);
                    for (int j = 0; j < 8; ++j) {
                        fp = (fp >> 1) ^ (Empty & (0 - (fp & 1)));
                    }
                    t[i] = fp;
                }
            }
        };
    }

    uint64_t avro_crc64(std::string_view bytes) noexcept {
        static const CrcTable table;
        uint64_t fp = 0xc15d213aa4d7a795ull;
        for (unsigned char b : bytes) {
            fp = (fp >> 8) ^ table.t[(fp ^ b) & 0xff];
        }
        return fp;
    }

    std::string avro_branch_name(const AvroSchemaData& s, uint32_t node) {
        return std::string(avro_branch_key(s.nodes[node]));
    }

    expected<avro_schema, error> avro_parse(const string& text) {
        json::options o;
        o.max_depth = 256;
        auto j = json::parse(text, o);
        if (!j) {
            return unexpected<error>(j.error());
        }
        tracked_ptr<AvroSchemaData> d = make_tracked<AvroSchemaData>();
        d->text = text;
        try {
            Parser p(*d);
            p.run(*j);
            d->free_walk = std::min<uint64_t>(d->nodes[d->root].walk, 1024 + 16 * uint64_t(text.size()));
            if (!avro_encode_defaults(*d, p.defaults_, p.values_)) {
                return unexpected<error>(error(errc::limit_exceeded, 0, string("avro schema: defaults that encode past 16 bytes a byte of its text")));
            }
        } catch (const Fail& f) {
            return unexpected<error>(error(errc::invalid_value, 0, string("avro schema: " + f.why)));
        }
        d->canonical = string(canonical_of(*d));
        d->fingerprint = avro_crc64(d->canonical);
        return AvroSchemaData::make(static_pointer_cast<const AvroSchemaData>(d));
    }
}

namespace sgcl::inline v1::encoding {
    expected<avro_schema, error> avro_schema::parse(const string& json_text) {
        return detail::avro_parse(json_text);
    }

    avro_schema::avro_schema(const string& json_text) {
        *this = parse(json_text).value();   // bad_expected_access<encoding::error> with parse's error (RULES 4 "Literals construct")
    }

    string avro_schema::canonical() const {
        return _s ? _s->canonical : string();
    }

    uint64_t avro_schema::fingerprint() const noexcept {
        return _s ? _s->fingerprint : 0;
    }

    string avro_schema::to_string() const {
        return _s ? _s->text : string();
    }

    string avro_schema::full_name() const {
        return _s ? _s->nodes[_s->root].name : string();
    }
}
