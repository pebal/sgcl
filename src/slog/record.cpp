//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/record.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/slog/detail/owned.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/slog/record.h>

#include <cstddef>

namespace sgcl::inline v1::slog {
    namespace {
        // The key of the one attribute as_group() gives for a described
        // type the program's code changed while it was copied, its value
        // the error's text (DESIGN 1522, 1529): text() knows it by address
        constexpr char ChangedGroupKey[] = "!ERROR";
    }

    string value::text() const {
        const detail::WalkChains chains(detail::WalkChains::kept_below(*_v));   // a value under a kept Record keeps its chain (DESIGN 1522, N2)
        detail::Lines w;
        w.redact = _tail.redact;   // the logger's list looks into a container or a document (DESIGN 1005)
        detail::Buf& b = w.line;
        switch (_v->kind) {
            case detail::Kind::String:
                b.put(_v->s.p, _v->s.n);
                break;
            case detail::Kind::Formatted: {
                auto t = detail::formatted(w.tmp, *_v);
                b.put(t);
                break;
            }
            case detail::Kind::Document: {
                string t = detail::document_text(*_v, _tail.redact);
                b.put(t.data(), t.size());
                break;
            }
            case detail::Kind::Any:
                detail::go_text(b, _v->obj.p, _v->obj.ops, nullptr, nullptr, 0, nullptr, _v->view, _tail.redact);
                break;
            case detail::Kind::Owned:
                b.put(_v->s.p + _v->s.n, _v->count);
                break;
            case detail::Kind::Group:
            case detail::Kind::Record: {
                const attrs group = as_group();
                if (group._n == 1 && group._a->key == ChangedGroupKey) [[unlikely]] {   // changed while copied: the error's text alone
                    b.put(group._a->value.s.p, group._a->value.s.n);
                    break;
                }
                b.put('[');
                bool first = true;
                for (attr a : group) {
                    if (!first) {
                        b.put(' ');
                    }
                    first = false;
                    b.put(a.key().data(), a.key().size());
                    b.put('=');
                    string t = a.value().text();
                    b.put(t.data(), t.size());
                }
                b.put(']');
                break;
            }
            default:
                detail::text_value(w, *_v);
        }
        return string(b.data(), b.size());
    }

    string value::json() const {
        const detail::WalkChains chains(detail::WalkChains::kept_below(*_v));
        detail::Lines w;
        w.redact = _tail.redact;
        detail::Buf& b = w.line;
        if (_v->kind == detail::Kind::Group || _v->kind == detail::Kind::Record) {
            b.put('{');
            bool first = true;
            detail::RecordPath here;
            const detail::RecordPath* path = detail::path_below(*_v, nullptr, here);
            bool changed = false;
            detail::for_each_child(*_v, _tail, path, [&](const detail::Attr& c) {
                if (detail::changed_mark(c)) [[unlikely]] {
                    changed = true;
                    return;
                }
                detail::json_attr(w, c, first, _tail, detail::child_depth(*_v, 0), path);
            });
            b.put('}');
            if (changed) [[unlikely]] {   // the program's code changed it while it was written: the error's text alone
                detail::Value e;
                detail::changed_value(e);
                b.resize_down(0);
                detail::json_value(w, e);
            }
        } else {
            detail::json_value(w, *_v);
        }
        return string(b.data(), b.size());
    }

    record record::clone() const {
        tracked_ptr<detail::RecordCopy> copy = make_tracked<detail::RecordCopy>();
        detail::copy_record(*this, copy->arena, copy->data);
        record r;
        r._d = copy->data;
        r._owner = copy;
        return r;
    }

    void detail::copy_record(const record& r, Arena& ar, RecordData& d) {
        const RecordData& from = Access::data(r);
        const WalkChains chains;   // a clone made inside another walk looks at none of its optionals (DESIGN 1522, N2)
        Lines w;
        w.redact = from.tail.redact;   // a container or a document copied with the look done; the copy keeps no list
        d = from;
        d.msg = ar.copy(from.msg, from.msg_n);
        size_t n = 0;
        for (auto i = r.begin(); i != r.end(); ++i) {
            ++n;
        }
        Attr* a = ar.attrs(n);
        size_t k = 0;
        for (auto i = r.begin(); i != r.end() && k < n; ++i, ++k) {
            copy_attr(ar, w, *Access::of(*i), a[k], from.tail, 0);
        }
        d.attrs = a;
        d.n = n;
        d.tail = Tail{};
    }
}

namespace sgcl::inline v1::slog {
    auto value::type() const noexcept -> kind {
        switch (_v->kind) {
            case detail::Kind::Null: return kind::null;
            case detail::Kind::Bool: return kind::boolean;
            case detail::Kind::Int: return kind::int64;
            case detail::Kind::Uint: return kind::uint64;
            case detail::Kind::Float: return kind::float64;
            case detail::Kind::String:
            case detail::Kind::Formatted:
            case detail::Kind::Document: return kind::string;
            case detail::Kind::Duration: return kind::duration;
            case detail::Kind::Time: return kind::time;
            case detail::Kind::Group:
            case detail::Kind::Record: return kind::group;
            case detail::Kind::Any:
            case detail::Kind::Owned: return kind::any;
            case detail::Kind::Splice: return kind::null;
        }
        return kind::null;
    }

    size_t attrs::size() const noexcept {
        size_t k = 0;
        for (auto i = begin(); i != end(); ++i) {
            ++k;
        }
        return k;
    }

    attrs attrs::_group(const detail::Value& v, const detail::Tail& t, const tracked_ptr<const void>& owner) {
        if (v.kind == detail::Kind::Group) {
            return attrs(v.g, v.count, t, owner);
        }
        if (v.kind == detail::Kind::Record) {
            const detail::WalkChains chains(detail::WalkChains::kept_below(v));
            tracked_ptr<detail::RecordCopy> copy = make_tracked<detail::RecordCopy>();
            detail::Lines w;
            w.redact = t.redact;   // its containers copied with the look done
            detail::Value g;
            detail::copy_children(copy->arena, w, v, g, t, 0);
            if (g.kind != detail::Kind::Group) [[unlikely]] {   // changed while copied: one attribute, the error's text
                detail::Attr* a = copy->arena.attrs(1);
                a->key = ChangedGroupKey;
                a->key_n = sizeof ChangedGroupKey - 1;
                a->value = g;
                return attrs(a, 1, detail::Tail{}, copy);
            }
            return attrs(g.g, g.count, detail::Tail{}, copy);
        }
        return attrs();
    }
}
