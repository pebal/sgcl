//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/settings.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/settings.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        bool settings_iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                char x = a[i], y = b[i];
                x = x >= 'A' && x <= 'Z' ? char(x + 32) : x;
                y = y >= 'A' && y <= 'Z' ? char(y + 32) : y;
                if (x != y) {
                    return false;
                }
            }
            return true;
        }

        SettingsPaths::SettingsPaths(void* scratch, const ValueOps* ops, CallView view) noexcept
        : _p(scratch), _ops(ops) {
            _views.use(view);
        }

        bool SettingsPaths::convert(const std::vector<std::string>& path, std::string_view text, std::vector<std::string>& names, json& out, std::string& why) {
            void* p = _p;
            const ValueOps* ops = _ops;
            names.clear();
            const MapperTable* list = nullptr;
            const MapperEntry* field = nullptr;
            std::vector<std::unique_ptr<field_list>> lists;
            // the views of the entries the path goes through, in force below
            // them as a format has them (taken back at the end)
            struct Scopes {
                ViewSet& views;
                size_t pushed = 0;

                ~Scopes() {
                    while (pushed) {
                        views.pop();
                        --pushed;
                    }
                }
            } scopes{_views};
            for (const auto& part : path) {
                while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                    p = ops->emplace(p);
                    ops = ops->inner();
                }
                if (ops->kind == ValueKind::map) {
                    names.push_back(part);   // a map's key, as it is
                    ops = ops->inner();
                    p = nullptr;
                    list = nullptr;
                    field = nullptr;
                    if (ops->kind == ValueKind::record) {
                        why = "a map of records is set by the file alone";
                        failure = errc::type_mismatch;
                        return false;
                    }
                    continue;
                }
                if (ops->kind != ValueKind::record || !p) {
                    why = p ? "no setting of that name" : "a group set through a setter is set by the file alone";
                    failure = p ? errc::unknown_field : errc::type_mismatch;
                    return false;
                }
                lists.push_back(std::make_unique<field_list>());
                const MapperTable* t = record_table(p, ops, _views, *lists.back());
                const MapperEntry* found = nullptr;
                if (t) {
                    for (const MapperEntry& f : *t) {
                        if (!(f.flags & NoSet) && settings_iequal(f.name, part)) {
                            found = &f;
                        }
                    }
                }
                if (!found) {
                    why = "no setting of that name";
                    failure = errc::unknown_field;
                    return false;
                }
                names.push_back(std::string(found->name));
                if (found->flags & Viewed) {
                    const MapperAccessor& a = t->accessors[found->accessor - 1];
                    scopes.pushed += _views.push(a.view_of, a.view);
                }
                list = t;
                field = found;
                // a value set through a setter has no place to walk into
                p = (found->flags & SetsThrough) ? nullptr : found->at(p);
                ops = found->ops;
            }
            return _value(ops, list, field, text, out, why);
        }

        bool SettingsPaths::_value(const ValueOps* ops, const MapperTable* list, const MapperEntry* f, std::string_view text, json& out, std::string& why) {
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                ops = ops->inner();
            }
            switch (ops->kind) {
                case ValueKind::boolean: {
                    static constexpr std::string_view yes[] = {"true", "1", "yes", "on"};
                    static constexpr std::string_view no[] = {"false", "0", "no", "off", ""};
                    for (auto y : yes) {
                        if (settings_iequal(text, y)) {
                            out = json(true);
                            return true;
                        }
                    }
                    for (auto n : no) {
                        if (settings_iequal(text, n)) {
                            out = json(false);
                            return true;
                        }
                    }
                    why = "expected a boolean, found \"" + std::string(text) + "\"";
                    failure = errc::type_mismatch;
                    return false;
                }
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating: {
                    auto n = json::parse(text);
                    if (!n || !n->is_number()) {
                        why = "expected a number, found \"" + std::string(text) + "\"";
                        failure = errc::type_mismatch;
                        return false;
                    }
                    out = *n;
                    return true;
                }
                case ValueKind::enumeration:
                    // a field of names() is read by its names alone
                    if (f && f->names_count) {
                        out = json(string(text));
                    } else if (auto n = json::parse(text); n && n->is_number()) {
                        out = *n;
                    } else {
                        out = json(string(text));   // a name of names()
                    }
                    return true;
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed: {
                    // a list: its elements separated by commas
                    json::builder b;
                    size_t at = 0;
                    while (at <= text.size() && !text.empty()) {
                        size_t comma = text.find(',', at);
                        std::string_view piece = text.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
                        while (!piece.empty() && piece.front() == ' ') {
                            piece.remove_prefix(1);
                        }
                        while (!piece.empty() && piece.back() == ' ') {
                            piece.remove_suffix(1);
                        }
                        json e;
                        // rules-lint: ok the field's C++ type nests: a level a sequence, set or fixed array inside the type, a record or a map refused, so no input chooses the depth
                        if (!_value(ops->inner(), list, f, piece, e, why)) {
                            return false;
                        }
                        b.push_back(e);
                        if (comma == std::string_view::npos) {
                            break;
                        }
                        at = comma + 1;
                    }
                    out = b.build();
                    return true;
                }
                case ValueKind::record:
                case ValueKind::map:
                    why = "a group of settings is set by the file alone, or by its fields one at a time";
                    failure = errc::type_mismatch;
                    return false;
                default:
                    out = json(string(text));
                    return true;
            }
        }

        json settings_put(const json& obj, const std::vector<std::string>& names, const json& value) {
            vector<json> bases;   // bases[i]: the object names[i] is set in
            bases.reserve(names.size());
            json at = obj;
            for (size_t i = 0; i < names.size(); ++i) {
                bases.push_back(at.is_object() ? at : json::object({}));
                if (i + 1 < names.size()) {
                    at = bases[i][string(names[i])];
                }
            }
            json v = value;
            for (size_t i = names.size(); i-- > 0;) {
                v = bases[i].set(string(names[i]), v);
            }
            return v;
        }

        std::string path_text(const std::vector<std::string>& path) {
            std::string s;
            for (const auto& p : path) {
                if (!s.empty()) {
                    s += '.';
                }
                s += p;
            }
            return s;
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        error settings_error(errc code, const std::string& where, const std::string& words) {
            error e(code, 0, string(where + ": " + words));
            ErrorAccess::without_place(e);
            return e;
        }
    }
}
