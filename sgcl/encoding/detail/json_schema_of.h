//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/encoding/json_schema.h>   // included at the end of json_schema.h, after what it builds on (a header of its own compiles too)

// Included by json_schema.h after the class: json_schema::of<T>(), the JSON
// Schema (draft 2020-12) of the JSON json::stringify writes of a T, made from
// T's description (or a view of it: of(view)): its fields, their options
// (required, names, quoted, tagged) and their constraints (min, max, length,
// pattern, one_of); a view's computed entries by what their getters give, a
// value form as its value, a scalar's representations as an object of them.
//
// The walk is over a value of T made for it, default-constructed, whose
// optionals and pointers it fills and whose containers it gives one element,
// so that every type under T has an object to describe; a type met again
// inside itself (a tree's node) goes to $defs and is referred to by $ref.
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/json.h>

#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <unordered_set>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        class JsonSchemaOf {
        public:
            SGCL_API json schema(void* p, const ValueOps* ops);

            // The views of the call and of the entries the walk is in
            ViewSet views;

        private:
            static json _type(const char* t) {
                return json::object({{string("type"), json(string(t))}});
            }

            SGCL_API static json _with(const json& base, std::initializer_list<json::member> more);

            // The constraint of the field, over the value's schema
            SGCL_API static json _constrained(json s, const ValueOps* ops, const MapperTable* list, const MapperEntry* f);

            SGCL_API json _schema(void* p, const ValueOps* ops, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            // An element of a container: the field's names and quoted reach it
            SGCL_API json _element(void* e, const ValueOps* in, const MapperTable* list, const MapperEntry* f, uint32_t depth);

            SGCL_API json _record(void* p, const ValueOps* ops, uint32_t depth);

            // The object of a table's readable entries (a record's fields, a
            // scalar's representations)
            SGCL_API json _entries(void* p, const MapperTable& t, uint32_t depth);

            // The schema of what a view's unnamed entry gives
            SGCL_API json _value_form(void* p, const ValueOps* ops, const MapperTable& t, uint32_t depth);

            SGCL_API json _ref(const ValueOps* ops);

            // How deep the walk goes into the program's type: a level an
            // optional, a pointer, an element, a field, an alternative or a
            // value form; past it std::invalid_argument, as avro_schema::of
            // refuses past the same 64. A level's frames take at most about
            // 1 KB in an optimized build (the field list of a type described
            // object by object is the walk's, a depth each, never a frame's),
            // so the deepest type fits a thread of 128 KB with half of it
            // left (EncodingRecursionRows.JsonSchemaOfAType64LevelsDeep)
            static constexpr uint32_t MaxDepth = 64;

            std::unordered_set<const ValueOps*> _open;
            std::unordered_map<const ValueOps*, std::string> _names;
            json::builder _defs;
            FieldFrames _frames;
        };
    }

    template<class T>
    json json_schema::of() {
        static_assert(std::is_default_constructible_v<T>, "json_schema::of<T>: T needs a default constructor");
        T scratch{};
        detail::JsonSchemaOf s;
        return s.schema(std::addressof(scratch), detail::value_ops<T>());
    }

    template<class T>
    json json_schema::of(const mapper_view<T>& view) {
        static_assert(std::is_default_constructible_v<T>, "json_schema::of(view): T needs a default constructor");
        T scratch{};
        detail::JsonSchemaOf s;
        s.views.use(detail::MapperAccess::call(view));
        return s.schema(std::addressof(scratch), detail::value_ops<T>());
    }
}
