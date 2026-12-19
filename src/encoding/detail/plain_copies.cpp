//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>   // ViewSet
#include <src/core/detail/depth_guard.h>
#include <src/encoding/detail/plain_copies.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    bool copy_plain(void* to, const void* from, const ValueOps* ops, uint32_t& depth) {
        DepthGuard guard(depth);
        if (!guard) [[unlikely]] {
            return false;
        }
        switch (ops->kind) {
            case ValueKind::boolean:
                ops->set_bool(to, ops->get_bool(from));
                return true;
            case ValueKind::signed_integer:
                return ops->set_int(to, ops->get_int(from));
            case ValueKind::unsigned_integer:
                return ops->set_uint(to, ops->get_uint(from));
            case ValueKind::enumeration:
                // its underlying type signed or not: the one that takes it
                return ops->set_int(to, ops->get_int(from)) || ops->set_uint(to, ops->get_uint(from));
            case ValueKind::floating:
                ops->set_double(to, ops->get_double(from));   // a float through a double: exact
                return true;
            case ValueKind::string:
                return ops->set_text(to, std::string_view(reinterpret_cast<const char*>(ops->byte_data(from)), ops->count(from)));
            case ValueKind::optional:
                if (!ops->has_value(from)) {
                    ops->reset(to);
                    return true;
                }
                // an engaged copy is filled again in place (a vector's
                // capacity kept: one scratch value filled for each entry
                // allocates once it holds the largest), never made anew
                return copy_plain(ops->has_value(to) ? const_cast<void*>(ops->value(to)) : ops->emplace(to), ops->value(from), ops->inner(), depth);
            case ValueKind::tuple:
            case ValueKind::fixed:
                for (size_t i = 0; i < ops->fixed_count; ++i) {
                    const ValueOps* a = nullptr;
                    const ValueOps* b = nullptr;
                    void* t = ops->element(to, i, &a);
                    const void* f = ops->element_of(from, i, &b);
                    if (!copy_plain(t, f, b, depth)) {
                        return false;
                    }
                }
                return true;
            case ValueKind::sequence: {
                // a std vector: its elements by index, added by core as a
                // read adds them (std's push_back, no code of the program)
                if (!ops->element_of) {
                    return false;
                }
                struct Ctx {
                    const void* from;
                    const ValueOps* ops;
                    size_t i;
                    size_t n;
                    uint32_t* depth;
                } ctx{from, ops, 0, ops->count(from), &depth};
                return ops->read_elements(to, &ctx, [](void* c) {
                    auto& x = *static_cast<Ctx*>(c);
                    return x.i < x.n;
                }, [](void* c, void* e) {
                    auto& x = *static_cast<Ctx*>(c);
                    const ValueOps* eo = nullptr;
                    const void* f = x.ops->element_of(x.from, x.i++, &eo);
                    return copy_plain(e, f, eo, *x.depth);
                }, nullptr /* a std vector (core's IsPlain kinds): no code of the program in it; DESIGN 1568 */);
            }
            default:
                return false;   // no kind a container of std's holds (core's IsPlain)
        }
    }

    namespace {
        bool scalar_kind(ValueKind k) noexcept {
            switch (k) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::enumeration:
                    return true;
                default:
                    return false;
            }
        }
    }

    constinit TestCount plain_copies_gathered;

    namespace {
        constexpr int PlainViewDepth = 8;    // levels of an element's type viewed_inside looks through
        constexpr int PlainViewSteps = 64;   // and its parts in all

        // The first element of a container of std's, or a map's first
        // value, by std's iteration, which stops there; null for an empty
        // one (looked) and for a map whose key's text would be the
        // program's code (not looked)
        const void* first_element(const void* container, const ValueOps* ops, bool& looked) {
            const void* first = nullptr;
            looked = false;
            if (ops->kind == ValueKind::map) {
                switch (ops->key()->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::string:
                        break;
                    default:
                        return nullptr;   // a key of the program's: its to_text
                }
                (void)ops->for_each_entry_in(container, &first, [](void* c, std::string_view, const void* v) {
                    *static_cast<const void**>(c) = v;
                    return false;
                }, EntryOrder::unsorted);
            } else {
                (void)ops->for_each(container, &first, [](void* c, const void* e) {
                    *static_cast<const void**>(c) = e;
                    return false;
                });
            }
            looked = true;
            return first;
        }
    }

    ViewedInside viewed_inside(const void* container, const ValueOps* ops, const void* views, ViewFind find) {
        const ValueOps* top = ops->inner();
        if (find(views, top)) {
            return ViewedInside::yes;   // over the element's type: no element looked at
        }
        if (scalar_kind(top->kind) || top->kind == ValueKind::string || top->kind == ValueKind::json) {
            return ViewedInside::no;    // no type inside it
        }
        // the parts' types read from the first element (a range's iterator
        // walked to it, not counted: a library range's count is a walk of
        // the program's iterator)
        bool looked = false;
        const void* first = first_element(container, ops, looked);
        if (looked ? !first : !ops->count(container)) {
            return ViewedInside::empty;   // no element: nothing read, no code run
        }
        struct Part {
            const ValueOps* o;
            const void* v;   // an object of the type, or null (none looked at)
            int depth;
        };
        Part stack[PlainViewSteps + 1];
        size_t n = 0;
        int steps = 0;
        stack[n++] = Part{top, first, 0};
        while (n) {
            const Part at = stack[--n];
            const ValueOps* o = at.o;
            if (!o || at.depth > PlainViewDepth || find(views, o)) {
                return ViewedInside::yes;
            }
            switch (o->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::string:
                case ValueKind::enumeration:
                case ValueKind::json:
                    continue;
                case ValueKind::optional:
                    if (++steps > PlainViewSteps) {
                        return ViewedInside::yes;
                    }
                    stack[n++] = Part{o->inner(), at.v && o->has_value(at.v) ? o->value(at.v) : nullptr, at.depth + 1};
                    continue;
                case ValueKind::fixed:
                case ValueKind::sequence: {
                    if (++steps > PlainViewSteps) {
                        return ViewedInside::yes;
                    }
                    const ValueOps* e = o->inner();
                    const void* v = nullptr;
                    if (at.v && o->element_of && (o->kind == ValueKind::fixed ? o->fixed_count : o->count(at.v))) {
                        v = o->element_of(at.v, 0, &e);
                    }
                    stack[n++] = Part{e, v, at.depth + 1};
                    continue;
                }
                case ValueKind::tuple:
                    if (!at.v) {
                        return ViewedInside::yes;   // its parts' types are reached through an object
                    }
                    for (size_t i = 0; i < o->fixed_count; ++i) {
                        if (++steps > PlainViewSteps) {
                            return ViewedInside::yes;
                        }
                        const ValueOps* e = nullptr;
                        const void* v = o->element_of(at.v, i, &e);
                        stack[n++] = Part{e, v, at.depth + 1};
                    }
                    continue;
                default:
                    return ViewedInside::yes;   // no plain kind: copied where the copier can, else the own iteration
            }
        }
        return ViewedInside::no;
    }

    namespace {
        bool set_find(const void* views, const ValueOps* o) noexcept {
            return static_cast<const ViewSet*>(views)->find(o) != nullptr;
        }
    }

    bool plain_viewed_inside(const void* container, const ValueOps* ops, const ViewSet& views) {
        return viewed_inside(container, ops, &views, &set_find) == ViewedInside::yes;
    }

    PlainCopies::~PlainCopies() {
        if (_eo && _eo->clear && !scalar_kind(_eo->kind) && _block) {
            const size_t n = _values ? 1 : _n;
            for (size_t i = 0; i < n; ++i) {
                _eo->clear(_block + i * _stride);
            }
        }
        *static_cast<char* volatile*>(&_block) = nullptr;   // no raw address into the block left (RULES 3.5)
    }

    void PlainCopies::start(const ValueOps* container, size_t n, OtherCopy other) {
        if (plain_copies_gathered.armed.load(std::memory_order_relaxed)) [[unlikely]] {
            plain_copies_gathered.count.fetch_add(1, std::memory_order_relaxed);   // a test's count alone
        }
        _eo = container->inner();
        _stride = container->stage_stride;
        _cap = n;
        _other = other;
        _strings = _eo->kind == ValueKind::string;
        _values = _strings || scalar_kind(_eo->kind);
        if (_values) {
            if (_eo->kind == ValueKind::string) {
                _ends.reserve(n);
            } else {
                _bits.reserve(n);
            }
            _block = static_cast<char*>(container->stage(1, _owner));   // the one scratch element
        } else {
            _block = static_cast<char*>(container->stage(n, _owner));
        }
    }

    bool PlainCopies::_add_composite(const void* e) {
        if (_n == _cap) [[unlikely]] {
            return false;   // never for std's: its iteration gives its count
        }
        // a composite (a value kind past its count: refused above; add
        // takes the values inline)
        void* to = _block + _n * _stride;
        uint32_t depth = 0;
        if (!copy_plain(to, e, _eo, depth)) {
            if (!_other.copy) {
                return false;
            }
            _other.copy(_other.ctx, to, e, _eo);   // over what copy_plain left: a value of the type all the same
        }
        ++_n;
        return true;
    }

    bool PlainCopies::gather(const void* container, const ValueOps* ops) {
        // the plain walk: std's count and iteration, the table's reads,
        // nothing of the program's for std's containers
        start(ops, ops->count(container));
        struct Ctx {
            PlainCopies* self;
            bool ok;
        } ctx{this, true};
        (void)ops->for_each(container, &ctx, [](void* c, const void* e) {
            auto& x = *static_cast<Ctx*>(c);
            if (x.self->_n == x.self->_cap) {
                return false;   // never for std's: its iteration gives its count
            }
            if (!x.self->add(e)) {
                x.ok = false;
                return false;
            }
            return x.self->_n < x.self->_cap;   // no step of the iteration past the last: a range's iterator may be the program's
        });
        return ctx.ok;
    }

    bool PlainEntries::gather(const void* map, const ValueOps* ops) {
        // core's plain walk in the map's own order: std's count and
        // iteration, the table's reads and the keys' texts
        const size_t n = ops->count(map);
        _values.start(ops, n);
        _ends.reserve(n);
        struct Ctx {
            PlainEntries* self;
            size_t n;
            bool ok;
        } ctx{this, n, true};
        const EntryFn add = [](void* c, std::string_view key, const void* v) {
            auto& x = *static_cast<Ctx*>(c);
            if (x.self->_ends.size() == x.n || !x.self->_values.add(v)) [[unlikely]] {
                x.ok = false;
                return false;
            }
            x.self->_keys.append(key);
            x.self->_ends.push_back(x.self->_keys.size());
            return x.self->_ends.size() < x.n;   // no step of the iteration past the last
        };
        const ValueKind k = ops->key()->kind;
        if (k == ValueKind::text || k == ValueKind::custom_json) [[unlikely]] {
            // a key whose text is the program's (its to_text): core's walk in
            // the keys' order, which runs it on a copy of each key and finds
            // the entry again by it, never inside std's iteration (an entry
            // the text's code erases is passed over); the entries then in
            // that order
            (void)ops->for_each_entry_in(map, &ctx, add, EntryOrder::sorted);
        } else {
            (void)ops->for_each_entry(map, &ctx, add, false);
        }
        return ctx.ok;
    }

    void PlainEntries::sort_by_keys() {
        const size_t n = _ends.size();
        if (n < 2) {
            return;
        }
        // in order already (a std::map of strings by std::less): no sort
        bool sorted = true;
        for (size_t i = 1; i < n && sorted; ++i) {
            sorted = key(i - 1) <= key(i);
        }
        if (sorted) {
            return;
        }
        std::vector<size_t> order(n);   // plain: the call's working memory (3.6 d)
        for (size_t i = 0; i < n; ++i) {
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [this](size_t a, size_t b) noexcept {
            const std::string_view x = key(a);
            const std::string_view y = key(b);
            return x != y ? x < y : a < b;
        });
        _order = std::move(order);
    }

    bool PlainEntries::each(void* ctx, EntryFn fn) {
        for (size_t i = 0; i < size(); ++i) {
            if (!fn(ctx, key(i), value(i))) {
                return false;
            }
        }
        return true;
    }
}
