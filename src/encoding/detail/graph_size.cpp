//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/encoding/detail/graph_size.h>

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/json.h>   // IWYU pragma: keep (encoding::json, the type ValueOps::to_json returns: a type of an expression, which the tool does not count)

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // Whether a value of the type counts one, whatever it is: a number,
        // a pointer
        bool counts_one(const ValueOps* ops) noexcept {
            switch (ops->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::enumeration:
                case ValueKind::pointer:
                    return true;
                default:
                    return false;
            }
        }

        bool is_container(const ValueOps* ops) noexcept {
            return ops->kind == ValueKind::sequence || ops->kind == ValueKind::fixed || ops->kind == ValueKind::set || ops->kind == ValueKind::map;
        }
    }

    size_t GraphSize::of(const void* object, const ValueOps* ops) {
        _by_places = graph_walks_by_places;
        _n = 0;
        const bool barrier = _views.open->object();   // held: the open values below not read again inside
        _part(object, ops, _views.root);
        _run(0);
        if (barrier) {
            _views.open->close(1);
        }
        return _n;
    }

    void GraphSize::_part(const void* p, const ValueOps* ops, const ViewLink* chain) {
        ++_n;
        _value(p, ops, chain);
    }

    void GraphSize::_value(const void* p, const ValueOps* ops, const ViewLink* chain) {
        if (!graph_form(chain, ops)) [[likely]] {
            if (counts_one(ops)) {
                return;
            }
            if (graph_leaf(ops)) {
                _text(p, ops);
                return;
            }
            if (is_container(ops) && ops->kind != ValueKind::map && ops->own_iteration && counts_one(ops->inner()) && !graph_form(chain, ops->inner())) {
                _n += ops->kind == ValueKind::fixed ? ops->fixed_count : ops->count(p);
                return;
            }
        }
        _todo.push_back(Todo{p, ops, chain, Whole});
    }

    void GraphSize::_text(const void* p, const ValueOps* ops) {
        if (ops->kind == ValueKind::string) {
            _n += ops->count(p);
            return;
        }
        if (graph_runs_program(ops)) {
            _views.open->ran();   // (read again before the next read: _run, _inside)
        }
        _n += ops->kind == ValueKind::text ? ops->get_text(p).size() : ops->to_json(p).to_string().size();
    }

    void GraphSize::_run(size_t bottom) {
        GraphOpen& open = *_views.open;
        while (_todo.size() > bottom) {
            const size_t top = _todo.size() - 1;
            const Todo next = _todo[top];
            if (next.index == Close) {
                _todo.resize(top);
                open.close(1);
                continue;
            }
            if (next.index == Whole || next.index == Part) {
                _todo.resize(top);
                open.check();   // the value's place: under the open values
                if (next.index == Part) {
                    _part(next.p, next.ops, next.views);
                } else {
                    _visit(next.p, next.ops, next.views);
                }
                continue;
            }
            // a vector's, a deque's or a fixed array's next element, as
            // GraphCount has it
            if (next.index > 0 && open.top_element(next.p, next.index - 1)) {
                open.close(1);
            }
            open.check();
            const size_t n = next.ops->kind == ValueKind::fixed ? next.ops->fixed_count : next.ops->count(next.p);
            if (next.index >= n) {
                _todo.resize(top);
                continue;
            }
            _todo[top].index = next.index + 1;
            const ValueOps* in = nullptr;
            const void* e = next.ops->element_of(next.p, next.index, &in);
            if (!graph_reread(in)) {
                _part(e, in, next.views);
                continue;
            }
            open.element(next.p, next.ops, next.index, e, n);
            _part(e, in, next.views);
            if (_todo.size() == top + 1) {
                open.close(1);   // nothing of it left to read
            }
        }
    }

    void GraphSize::_opened(const void* v, const ValueOps* in, const ViewLink* chain) {
        // what an optional or a variant holds, its open value closed when
        // that is read: at once, or by a todo under what it puts on the stack
        const size_t mark = _todo.size();
        _todo.push_back(Todo{nullptr, nullptr, nullptr, Close});
        _value(v, in, chain);
        if (_todo.size() == mark + 1) {
            _todo.resize(mark);
            _views.open->close(1);
        }
    }

    void GraphSize::_visit(const void* p, const ValueOps* ops, const ViewLink* chain) {
        if (const MapperTable* t = graph_form(chain, ops)) [[unlikely]] {
            const ValueOps* o = t->value_form->value_ops;
            if (counts_one(o)) {
                return;   // a number, a pointer: not asked for
            }
            const ViewLink* below = chain;
            const void* v = graph_value_form(_views, *t, p, ops, o, below);
            _views.open->check();
            _value(v, o, below);
            return;
        }
        switch (ops->kind) {
            case ValueKind::optional: {
                if (!ops->has_value(p)) {
                    return;
                }
                const void* v = ops->value(p);
                if (graph_reread(ops->inner())) {
                    _views.open->optional(p, ops, v);
                    _opened(v, ops->inner(), chain);
                } else {
                    _value(v, ops->inner(), chain);
                }
                return;
            }
            case ValueKind::variant: {
                const ValueOps* in = nullptr;
                const void* v = ops->alternative(p, &in);
                if (!v) {
                    return;
                }
                if (graph_reread(in)) {
                    _views.open->variant(p, ops, ops->index(p), v);
                    _opened(v, in, chain);
                } else {
                    _value(v, in, chain);
                }
                return;
            }
            case ValueKind::record:
                _record(p, ops, chain);
                return;
            case ValueKind::tuple:
                for (size_t i = 0; i < ops->fixed_count; ++i) {
                    const ValueOps* in = nullptr;
                    const void* v = ops->element_of(p, i, &in);
                    _todo.push_back(Todo{v, in, chain, Part});
                }
                return;
            default:
                if (graph_indexed(ops)) {
                    _todo.push_back(Todo{p, ops, chain, 0});
                } else {
                    _inside(p, ops, chain);
                }
        }
    }

    SGCL_NOINLINE void GraphSize::_record(const void* p, const ValueOps* ops, const ViewLink* chain) {
        GraphOpen& open = *_views.open;
        field_list list;
        const MapperTable& t = graph_table(_views, p, ops, chain, list);
        open.check();
        if (writes_value_form(t)) {
            const ValueOps* o = t.value_form->value_ops;
            if (!counts_one(o)) {
                const ViewLink* below = chain;
                const void* v = graph_value_form(_views, t, p, ops, o, below);
                open.check();
                _value(v, o, below);
            }
            return;
        }
        for (const MapperEntry& f : t) {
            if (f.flags & NoGet) {
                continue;
            }
            const ViewLink* const below = graph_below(_views, chain, t, f);
            if (f.flags & GetsThrough) [[unlikely]] {
                const ValueOps* const gives = t.accessors[f.accessor - 1].value_ops;
                if (counts_one(gives) && !graph_form(below, gives)) {
                    ++_n;   // its getter not asked
                    continue;
                }
            }
            const ValueOps* o = nullptr;
            open.check();
            const void* v = graph_entry(_views, t, f, p, o);
            open.check();
            _part(v, o, below);
        }
    }

    SGCL_NOINLINE void GraphSize::_inside(const void* p, const ValueOps* ops, const ViewLink* chain) {
        struct Ctx {
            GraphSize* s;
            const ValueOps* in;
            const ViewLink* views;
        } ctx{this, ops->inner(), chain};
        GraphOpen& open = *_views.open;
        if (!graph_by_calls(_by_places) || _views.apart(p, ops, chain)) {
            // past the thread's stack, or elements at no place of their own:
            // kept, as the walk this one serves keeps them
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                if (ops->kind == ValueKind::map) {
                    _n += 1 + key.size();
                }
                if (graph_is_object_part(k.ops)) {
                    ++_n;
                } else {
                    _todo.push_back(Todo{k.at, k.ops, chain, Part});
                }
            };
            graph_keep(_views, p, ops, chain, _views.given != nullptr, keep);
            return;
        }
        const GraphWalk walk = graph_walk_code(_views, p, ops, chain, false);
        if (ops->kind == ValueKind::map) {
            graph_entries_own(open, p, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                auto* x = static_cast<Ctx*>(c);
                x->s->_views.open->check();
                x->s->_n += 1 + key.size();
                const size_t bottom = x->s->_todo.size();
                x->s->_part(v, x->in, x->views);
                x->s->_run(bottom);
                return true;
            }, walk);
            return;
        }
        graph_for_each(open, p, ops, &ctx, [](void* c, const void* e) {
            auto* x = static_cast<Ctx*>(c);
            const size_t bottom = x->s->_todo.size();
            x->s->_part(e, x->in, x->views);
            x->s->_run(bottom);
            return true;
        }, walk);
    }
}
