//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/json_schema_of.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/detail/json_schema_of.h>
#include <sgcl/encoding/json.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding {
    namespace detail {
        auto JsonSchemaOf::schema(void* p, const ValueOps* ops) -> json {
            json root = _schema(p, ops, nullptr, nullptr, 0);
            json::builder b;
            b.set("$schema", json(string("https://json-schema.org/draft/2020-12/schema")));
            for (const auto& m : root.members()) {
                b.set(m.key, m.value);
            }
            if (_defs.size()) {
                b.set("$defs", _defs.build());
            }
            return b.build();
        }

        auto JsonSchemaOf::_with(const json& base, std::initializer_list<json::member> more) -> json {
            json::builder b;
            for (const auto& m : base.members()) {
                b.set(m.key, m.value);
            }
            for (const auto& m : more) {
                b.set(m.key, m.value);
            }
            return b.build();
        }

        auto JsonSchemaOf::_constrained(json s, const ValueOps* ops, const MapperTable* list, const MapperEntry* f) -> json {
            if (!list || !f) {
                return s;
            }
            const FieldConstraint* c = FieldAccess::constraint(*list, *f);
            if (!c) {
                return s;
            }
            ValueKind k = ops->kind;
            if (k == ValueKind::optional || k == ValueKind::pointer) {
                k = ops->inner()->kind;
            }
            json::builder b;
            for (const auto& m : s.members()) {
                b.set(m.key, m.value);
            }
            if (c->has_min) {
                b.set("minimum", json(c->min));
            }
            if (c->has_max) {
                b.set("maximum", json(c->max));
            }
            const bool text = k == ValueKind::string || k == ValueKind::text;
            const bool map = k == ValueKind::map;
            if (c->min_length) {
                b.set(text ? "minLength" : map ? "minProperties" : "minItems", json(uint64_t(c->min_length)));
            }
            if (c->max_length != SIZE_MAX) {
                b.set(text ? "maxLength" : map ? "maxProperties" : "maxItems", json(uint64_t(c->max_length)));
            }
            if (c->pattern) {
                b.set("pattern", json(string(c->pattern)));
            }
            if (c->one_of_count) {
                json::builder e;
                for (const char* v : list->one_of(*c)) {
                    e.push_back(json(string(v)));
                }
                b.set("enum", e.build());
            }
            return b.build();
        }

        auto JsonSchemaOf::_schema(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth) -> json {
            if (depth > MaxDepth) {
                throw std::invalid_argument("json_schema::of: types nested past 64 levels");
            }
            const bool quoted = f && (f->flags & AsString);
            if (!views.empty() && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer && ops->kind != ValueKind::record) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    // what the writer writes of a value a view is given for:
                    // its value form's, or the object of its representations
                    if (!t->count && t->value_form && t->value_form->get) {
                        return _value_form(p, ops, *t, depth);
                    }
                    if (t->count) {
                        ViewScope plain(views, ops);
                        // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
                        return _entries(p, *t, depth);
                    }
                }
            }
            switch (ops->kind) {
                case ValueKind::boolean:
                    return _type(quoted ? "string" : "boolean");
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer: {
                    if (quoted) {
                        return _type("string");
                    }
                    const int bits = 8 * ops->size;
                    if (ops->kind == ValueKind::unsigned_integer) {
                        const uint64_t hi = bits >= 64 ? UINT64_MAX : (uint64_t(1) << bits) - 1;
                        return _with(_type("integer"), {{string("minimum"), json(0)}, {string("maximum"), json(hi)}});
                    }
                    const int64_t hi = bits >= 64 ? INT64_MAX : (int64_t(1) << (bits - 1)) - 1;
                    return _with(_type("integer"), {{string("minimum"), json(-hi - 1)}, {string("maximum"), json(hi)}});
                }
                case ValueKind::enumeration:
                    if (list && f && f->names_count && !f->tag) {
                        json::builder e;
                        for (size_t i = 0; i < f->names_count; ++i) {
                            e.push_back(json(string(FieldAccess::name(*list, *f, i))));
                        }
                        return json::object({{string("enum"), e.build()}});
                    }
                    return _type(quoted ? "string" : "integer");
                case ValueKind::floating:
                    return _type(quoted ? "string" : "number");
                case ValueKind::string:
                case ValueKind::text:
                    return _type("string");
                case ValueKind::json:
                case ValueKind::custom_json:
                    return json::object({});
                case ValueKind::optional:
                case ValueKind::pointer: {
                    const ValueOps* in = ops->inner();
                    json inner;
                    if (in->kind == ValueKind::record && _open.count(in)) {
                        inner = _ref(in);
                    } else {
                        // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
                        inner = _schema(ops->emplace(p), in, list, f, depth + 1);
                    }
                    json::builder any;
                    any.push_back(inner);
                    any.push_back(_type("null"));
                    return json::object({{string("anyOf"), any.build()}});
                }
                case ValueKind::sequence:
                case ValueKind::set: {
                    json items = json::object({});
                    struct Ctx {
                        JsonSchemaOf* s;
                        const ValueOps* in;
                        const MapperTable* list;
                        const MapperEntry* f;
                        uint32_t depth;
                        json* items;
                        bool once = true;
                    } ctx{this, ops->inner(), list, f, depth, &items};
                    ops->read_elements(p, &ctx, [](void* c) {
                        auto* x = static_cast<Ctx*>(c);
                        const bool more = x->once;
                        x->once = false;
                        return more;
                    }, [](void* c, void* e) {
                        auto* x = static_cast<Ctx*>(c);
                        *x->items = x->s->_element(e, x->in, x->list, x->f, x->depth + 1);
                        return true;
                    }, nullptr /* no test: a scratch value the schema made for this probe alone, no place of the program's held across the call (DESIGN 1568) */);
                    json s = _with(_type("array"), {{string("items"), items}});
                    return ops->kind == ValueKind::set ? _with(s, {{string("uniqueItems"), json(true)}}) : s;
                }
                case ValueKind::fixed: {
                    json items = json::object({});
                    if (ops->fixed_count) {
                        const ValueOps* e = nullptr;
                        void* first = ops->element(p, 0, &e);
                        // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
                        items = _element(first, e, list, f, depth + 1);
                    }
                    return _with(_type("array"), {{string("items"), items}, {string("minItems"), json(uint64_t(ops->fixed_count))},
                                                 {string("maxItems"), json(uint64_t(ops->fixed_count))}});
                }
                case ValueKind::map: {
                    json values = json::object({});
                    struct Ctx {
                        JsonSchemaOf* s;
                        const ValueOps* in;
                        const ValueOps* key;
                        const MapperTable* list;
                        const MapperEntry* f;
                        uint32_t depth;
                        json* values;
                        bool once = true;
                    } ctx{this, ops->inner(), ops->key(), list, f, depth, &values};
                    ops->read_entries(p, &ctx, [](void* c, std::string_view& key) {
                        auto* x = static_cast<Ctx*>(c);
                        if (!x->once) {
                            return false;
                        }
                        x->once = false;
                        const auto k = x->key->kind;
                        key = k == ValueKind::signed_integer || k == ValueKind::unsigned_integer ? std::string_view("0")
                            : k == ValueKind::boolean                                            ? std::string_view("true")   // the text a bool key reads
                                                                                                 : std::string_view("k");
                        return true;
                    }, [](void* c, void* v) {
                        auto* x = static_cast<Ctx*>(c);
                        *x->values = x->s->_element(v, x->in, x->list, x->f, x->depth + 1);
                        return true;
                    });
                    return _with(_type("object"), {{string("additionalProperties"), values}});
                }
                case ValueKind::tuple: {
                    json::builder prefix;
                    for (size_t i = 0; i < ops->fixed_count; ++i) {
                        const ValueOps* e = nullptr;
                        // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
                        prefix.push_back(_schema(ops->element(p, i, &e), e, nullptr, nullptr, depth + 1));
                    }
                    return _with(_type("array"), {{string("prefixItems"), prefix.build()}, {string("items"), json(false)}});
                }
                case ValueKind::record:
                    return _record(p, ops, depth);
                case ValueKind::variant: {
                    if (!(list && f && f->tag)) {
                        return json::object({});   // a variant without a tag has no JSON
                    }
                    json::builder one;
                    for (size_t i = 0; i < ops->alternatives; ++i) {
                        const ValueOps* a = nullptr;
                        void* v = ops->emplace_alternative(p, i, &a);
                        // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
                        json alt = _schema(v, a, nullptr, nullptr, depth + 1);
                        // the tag's property over the alternative's own
                        json::builder props;
                        props.set(string(f->tag), json::object({{string("const"), json(string(FieldAccess::name(*list, *f, i)))}}));
                        json::builder req;
                        req.push_back(json(string(f->tag)));
                        for (const auto& m : alt["properties"].members()) {
                            props.set(m.key, m.value);
                        }
                        for (const auto& r : alt["required"].elements()) {
                            req.push_back(r);
                        }
                        one.push_back(json::object({{string("type"), json(string("object"))}, {string("properties"), props.build()}, {string("required"), req.build()}}));
                    }
                    return json::object({{string("oneOf"), one.build()}});
                }
            }
            return json::object({});
        }

        auto JsonSchemaOf::_element(void* e, const ValueOps* in, const MapperTable* list, const MapperEntry* f, uint32_t depth) -> json {
            if (in->kind == ValueKind::record && _open.count(in)) {
                return _ref(in);
            }
            // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
            return _schema(e, in, list, f, depth);
        }

        auto JsonSchemaOf::_record(void* p, const ValueOps* ops, uint32_t depth) -> json {
            const MapperTable* t = record_table(p, ops, views, _frames, depth);
            if (!t) {
                return json::object({});   // a type with no view: any value
            }
            if (writes_value_form(*t)) {
                return _value_form(p, ops, *t, depth);
            }
            _open.insert(ops);
            json s = _entries(p, *t, depth);
            _open.erase(ops);
            auto it = _names.find(ops);
            if (it != _names.end()) {
                // met inside itself: the schema is a definition, referred to
                _defs.set(string(it->second), s);
                return json::object({{string("$ref"), json(string("#/$defs/" + it->second))}});
            }
            return s;
        }

        auto JsonSchemaOf::_entries(void* p, const MapperTable& t, uint32_t depth) -> json {
            json::builder props;
            json::builder req;
            size_t n = 0, r = 0;
            for (const MapperEntry& fi : t) {
                if (fi.flags & NoGet) {
                    continue;   // a mapper's write-only entry: never written
                }
                ViewScope scope(views, t, fi);
                json s;
                if (!(fi.flags & GetsThrough)) {
                    // rules-lint: ok the program's type, no data: MaxDepth (64) levels, refused at _schema's entry; 64 levels took 54.3 KB of a 128 KB stack at most (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
                    s = _schema(fi.at(p), fi.ops, &t, &fi, depth + 1);
                } else {
                    // a computed entry: the schema of what its getter gives
                    auto emit = [&](const void* v, const ValueOps* o) -> bool {
                        s = _schema(const_cast<void*>(v), o, &t, &fi, depth + 1);
                        return true;
                    };
                    emit_entry(t, fi, p, emit);
                }
                s = _constrained(s, fi.ops, &t, &fi);
                props.set(string(fi.name), s);
                ++n;
                if (fi.flags & Required) {
                    req.push_back(json(string(fi.name)));
                    ++r;
                }
            }
            json::builder b;
            b.set("type", json(string("object")));
            b.set("properties", n ? props.build() : json::object({}));
            if (r) {
                b.set("required", req.build());
            }
            return b.build();
        }

        auto JsonSchemaOf::_value_form(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth) -> json {
            ViewScope plain(views, ops);
            json out = json::object({});
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                out = _schema(const_cast<void*>(v), o, nullptr, nullptr, depth + 1);
                return true;
            };
            emit_value_form(*t.value_form, p, emit);
            return out;
        }

        auto JsonSchemaOf::_ref(const ValueOps* ops) -> json {
            auto it = _names.find(ops);
            if (it == _names.end()) {
                it = _names.emplace(ops, "t" + std::to_string(_names.size() + 1)).first;
            }
            return json::object({{string("$ref"), json(string("#/$defs/" + it->second))}});
        }
    }
}
