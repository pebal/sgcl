//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/graph.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/detail/constraints.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>   // IWYU pragma: keep (encoding::json, the type ValueOps::to_json returns: a type of an expression, which the tool does not count)

#include <sgcl/encoding/graph.h>
#include <src/encoding/detail/graph_classes.h>
#include <src/encoding/detail/graph_given.h>
#include <src/encoding/detail/graph_sets.h>
#include <src/encoding/detail/graph_size.h>

#include <cmath>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        namespace {
            // Two words through the process's key in one go: KeyedHash::combine
            // hashes one and then the other, which costs deep_hash of a set of
            // records half as much again (DESIGN 1656); (a, b) and (b, a)
            // differ here too
            SGCL_INLINE_HOT size_t keyed_pair(uint64_t a, uint64_t b) noexcept {
                const uint64_t w[2] = {a, b};
                return sgcl::detail::KeyedHash{}(std::string_view(reinterpret_cast<const char*>(w), sizeof w));
            }

            // A map's keys hashed, an entry of a text met before by its
            // number among them too: deep_equal compares the entries of one
            // text by their order among themselves, whatever lies between
            // (a hash map's order is its history's). A map of the library's
            // keys has one entry a text, or a multimap's next to each other
            // as a rule, so they are numbered where the keys' texts are the
            // program's, or where the caller asks (GraphClasses: an answer
            // stands on it). The entries met lie in the hash's own buffers
            // (GraphKeyTexts), above those of the maps this one is in: the
            // first Near of them looked through, past that found by a table
            // sized once from the map's count
            class GraphKeys {
            public:
                GraphKeys(GraphKeyTexts& in, bool numbered, const void* map, const ValueOps* ops)
                    : _in(numbered ? &in : nullptr) {
                    if (_in) [[unlikely]] {
                        _first = in.entries.size();
                        _chars = in.chars.size();
                        _slots = in.slots.size();
                        _count = ops->own_iteration ? ops->count(map) : 0;   // (a program's own map: its code, not asked)
                    }
                }

                GraphKeys(const GraphKeys&) = delete;
                GraphKeys& operator=(const GraphKeys&) = delete;

                ~GraphKeys() {
                    if (_in) [[unlikely]] {
                        _in->entries.resize(_first);
                        _in->chars.resize(_chars);
                        _in->slots.resize(_slots);
                    }
                }

                SGCL_INLINE_HOT size_t hash(std::string_view key) {
                    const size_t h = sgcl::detail::KeyedHash{}(key);
                    return _in ? _nth(h, key) : h;
                }

            private:
                using Entry = GraphKeyTexts::Entry;

                static constexpr size_t Near = 16;
                static constexpr uint64_t Place = (uint64_t(1) << 40) - 1;

                // A slot of the table: the newest entry's number, from 1, of
                // those whose hashes end alike (each names the one before:
                // Entry::next), and above it one of 24 bits for each of them,
                // by the hash's highest. A new text so costs no branch but the
                // test of its bit, which another's seldom is
                static uint64_t _bit(size_t h) noexcept {
                    return uint64_t(1) << (40 + (uint64_t(uint32_t(uint64_t(h) >> 32)) * 24 >> 32));
                }

                SGCL_INLINE_HOT size_t _nth(size_t h, std::string_view key) {
                    const size_t n = _in->entries.size() - _first;
                    if (!_cap) [[likely]] {
                        const uint64_t bit = uint64_t(1) << (uint64_t(h) >> 58);
                        if (_near & bit) [[unlikely]] {
                            Entry* const e = _in->entries.data() + _first;
                            for (size_t i = 0; i < n; ++i) {
                                if (e[i].hash == h && _text(i) == key) {
                                    return keyed_pair(h, e[i].met++);
                                }
                            }
                        }
                        _near |= bit;
                        _add(h, key, 0);
                        if (n == Near) [[unlikely]] {
                            _table();
                        }
                        return h;
                    }
                    return _found(h, key, n);
                }

                SGCL_INLINE_HOT size_t _found(size_t h, std::string_view key, size_t n) {
                    if (n >= _cap) [[unlikely]] {
                        _table();   // more entries than the map said, or a map not asked
                    }
                    uint64_t& slot = _in->slots[_slots + (h & (_cap - 1))];
                    if (slot & _bit(h)) [[unlikely]] {
                        Entry* const e = _in->entries.data() + _first;
                        for (size_t i = size_t(slot & Place); i; i = e[i - 1].next) {
                            if (e[i - 1].hash == h && _text(i - 1) == key) {
                                return keyed_pair(h, e[i - 1].met++);
                            }
                        }
                    }
                    _add(h, key, size_t(slot & Place));
                    slot = (slot & ~Place) | _bit(h) | (n + 1);
                    return h;
                }

                SGCL_INLINE_HOT void _add(size_t h, std::string_view key, size_t next) {
                    _in->chars.append(key.data(), key.size());
                    _in->entries.push_back(Entry{h, _in->chars.size(), 1, next});
                }

                std::string_view _text(size_t i) const noexcept {
                    const Entry* const e = _in->entries.data() + _first + i;
                    const size_t from = i ? e[-1].end : _chars;
                    return std::string_view(_in->chars.data() + from, e->end - from);
                }

                SGCL_NOINLINE void _table() {
                    const size_t n = _in->entries.size() - _first;
                    const size_t of = std::max(n + 1, _cap ? size_t(0) : _count);
                    _cap = std::bit_ceil(of);
                    if (_first + of > _in->entries.capacity()) {
                        // never by a few: the entries of the outer maps grow
                        // between the inner ones, each of which comes here
                        _in->entries.reserve(std::max(_first + of, 2 * _in->entries.capacity()));
                    }
                    _in->slots.resize(_slots);
                    _in->slots.resize(_slots + _cap);
                    for (size_t i = 0; i < n; ++i) {
                        Entry& e = _in->entries[_first + i];
                        uint64_t& slot = _in->slots[_slots + (e.hash & (_cap - 1))];
                        e.next = size_t(slot & Place);
                        slot = (slot & ~Place) | _bit(e.hash) | (i + 1);
                    }
                }

                GraphKeyTexts* _in;
                size_t _first = 0;   // what the outer maps have in the buffers
                size_t _chars = 0;
                size_t _slots = 0;
                size_t _count = 0;   // the map's
                size_t _cap = 0;     // the table's slots; 0: none yet
                uint64_t _near = 0;  // a bit by the hash of each entry met before there is one
            };
        }

        auto GraphHashMemo::slot(const void* k, uint32_t type) -> Slot& {
            if ((_n + 1) * 4 > _cap * 3) {
                _grow();
            }
            Slot& s = _slots[_slot(k, type)];
            if (!s.key) {
                s.key = k;
                s.hash = 0;
                s.call = _call;
                s.type = type;
                s.state = done;
                ++_n;
            }
            return s;
        }

        SGCL_NOINLINE void GraphHashMemo::_grow() {
            const size_t old = _cap;
            std::unique_ptr<Slot[]> slots = std::move(_slots);
            _cap = old ? old * 2 : 16;
            _slots = std::make_unique<Slot[]>(_cap);
            for (size_t i = 0; i < old; ++i) {
                if (slots[i].key) {
                    _slots[_slot(slots[i].key, slots[i].type)] = slots[i];
                }
            }
        }

        size_t GraphHash::hash(const void* p, const ValueOps* ops) {
            return hash(p, ops, views.root);
        }

        size_t GraphHash::hash(const void* p, const ValueOps* ops, const ViewLink* chain) {
            _memo.next_call();
            _mode = M_memo;   // a second pass a description's exception left
            _cycle = false;
            _by_places = graph_walks_by_places;
            const size_t r = _walk(p, ops, chain);
            if (!_cycle) {
                return r;
            }
            return _cyclic(p, ops, chain);
        }

        size_t GraphHash::nodes(const void* p, const ValueOps* ops, const ViewLink* chain, GraphClasses& into) {
            classes = &into;
            _mode = M_nodes;
            _by_places = graph_walks_by_places;
            into.part();
            return _walk(p, ops, chain);
        }

        SGCL_NOINLINE void GraphHash::_part_of_nodes() {
            classes->part();
        }

        SGCL_NOINLINE size_t GraphHash::_joined(size_t r) {
            return classes->join(r);
        }

        SGCL_NOINLINE void GraphHash::_placed(size_t t, bool ends) {
            classes->place(t);
            if (ends) {
                classes->done();
            }
        }

        SGCL_NOINLINE bool GraphHash::_classed(const void* v, const ValueOps* ops, size_t& r) const noexcept {
            const uint32_t c = classes->of(v, views.types->of(ops->inner()));
            if (c == GraphClasses::None) {
                return false;
            }
            r = _mix(16, c);
            return true;
        }

        SGCL_NOINLINE size_t GraphHash::scalar_hash(const void* p, const ValueOps* ops) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    return _mix(1, ops->get_bool(p));
                case ValueKind::signed_integer:
                case ValueKind::enumeration:
                    return _mix(2, sgcl::detail::KeyedHash{}(uint64_t(ops->get_int(p))));
                case ValueKind::unsigned_integer:
                    return _mix(2, sgcl::detail::KeyedHash{}(ops->get_uint(p)));
                case ValueKind::floating:
                    return _mix(3, sgcl::detail::KeyedHash{}(ops->get_double(p)));   // -0 as 0, as == has them; every NaN alike
                case ValueKind::string:
                case ValueKind::text: {
                    const string s = ops->get_text(p);
                    return _mix(4, sgcl::detail::KeyedHash{}(s.as_string_view()));
                }
                default:
                    return _mix(5, ops->to_json(p).hash());
            }
        }

        size_t GraphHash::_walk(const void* p, const ValueOps* ops, const ViewLink* chain) {
            const size_t bottom = _frames.size();
            size_t r = 0;
            _cur = chain;
            if (!_begin(p, ops, r)) {
                return r;
            }
            bool have = false;
            for (;;) {
                Frame& f = _frames.top();
                if (_step(f, have, r)) {
                    have = false;
                    continue;
                }
                views.open->close(f.opened + (f.elem ? 1 : 0));
                _drop_parts(f.from);
                _frames.pop();
                if (_frames.size() == bottom) {
                    return r;
                }
                have = true;
            }
        }

        SGCL_NOINLINE size_t GraphHash::_cyclic(const void* p, const ValueOps* ops, const ViewLink* chain) {
            _nodes.clear();
            _edges.clear();
            _members.clear();
            _dfs.clear();
            _nodes.reserve(_memo.made_by_call());   // exactly its objects: the ones the call met first
            _counter = 0;
            _components = 0;
            _mode = M_edges;
            _walk(p, ops, chain);   // the root's edges: _edges up to k
            const size_t k = _edges.size();
            for (size_t e = 0; e < k; ++e) {
                if (_nodes[_edges[e]].pre == Unvisited) {
                    _tarjan(_edges[e]);
                }
            }
            _mode = M_given;
            _inside = 0;   // no component: every object its final hash
            const size_t r = _walk(p, ops, chain);
            _mode = M_memo;
            for (const SccNode& n : _nodes) {
                GraphHashMemo::Slot& s = _memo.slot(n.object, views.types->of(n.ops));
                s.hash = n.a;
                s.state = GraphHashMemo::done;
            }
            return r;
        }

        void GraphHash::_tarjan(size_t root) {
            _visit(root);
            while (!_dfs.empty()) {
                const size_t v = _dfs.back().node;
                const size_t e = _dfs.back().edge;
                if (e < _nodes[v].to) {
                    _dfs.back().edge = e + 1;
                    const size_t w = _edges[e];
                    if (_nodes[w].pre == Unvisited) {
                        _visit(w);
                    } else if (!(_nodes[w].low & Done)) {
                        _nodes[v].low = std::min(_nodes[v].low, _nodes[w].pre);   // on the stack: its component open
                    }
                    continue;
                }
                _dfs.pop_back();
                if (_nodes[v].low == _nodes[v].pre) {
                    _component(v);
                }
                if (!_dfs.empty()) {
                    SccNode& u = _nodes[_dfs.back().node];
                    u.low = std::min(u.low, _nodes[v].low);   // a component done has Done: no change
                }
            }
        }

        void GraphHash::_visit(size_t v) {
            _nodes[v].pre = _nodes[v].low = _counter++;
            _nodes[v].from = _edges.size();
            const void* object = _nodes[v].object;
            const ValueOps* ops = _nodes[v].ops;
            _walk(object, ops, views.root);   // M_edges: may add objects (_nodes grows); an object under the call's view alone
            _nodes[v].to = _edges.size();
            _members.push_back(v);
            _dfs.push_back(SccStep{v, _nodes[v].from});
        }

        void GraphHash::_component(size_t v) {
            size_t at = _members.size();
            do {
                --at;
            } while (_members[at] != v);
            const size_t mark = Done | _components++;
            for (size_t i = at; i < _members.size(); ++i) {
                _nodes[_members[i]].low = mark;
            }
            _mode = M_given;
            _inside = mark;
            _round = 0;
            bool alone = _members.size() - at == 1;
            if (alone) {
                for (size_t e = _nodes[v].from; e < _nodes[v].to; ++e) {
                    alone &= _edges[e] != v;
                }
            }
            if (alone) {
                _nodes[v].a = _mix(8, _walk(_nodes[v].object, _nodes[v].ops, views.root));
            } else {
                size_t sum = 0;
                for (size_t i = at; i < _members.size(); ++i) {
                    SccNode& n = _nodes[_members[i]];
                    n.a = _walk(n.object, n.ops, views.root);
                    sum += _mix(14, n.a);
                }
                _round = 1;
                for (size_t i = at; i < _members.size(); ++i) {
                    SccNode& n = _nodes[_members[i]];
                    n.b = _walk(n.object, n.ops, views.root);   // a pointer into the component: its object's a
                }
                _round = 2;
                for (size_t i = at; i < _members.size(); ++i) {
                    SccNode& n = _nodes[_members[i]];
                    n.a = _mix(8, _mix(_walk(n.object, n.ops, views.root), sum));   // ... its object's b
                }
            }
            _members.resize(at);
            _mode = M_edges;   // Tarjan's walk goes on
        }

        SGCL_NOINLINE size_t GraphHash::_given(const void* p, const void* v, const ValueOps* ops) {
            if (_mode == M_nodes) {
                if (classes->link(v, views.types->of(ops->inner()), ops->inner()) && p) {
                    views.hold(p, ops);
                }
                return 7;
            }
            GraphHashMemo::Slot& s = _memo.slot(v, views.types->of(ops->inner()));
            if (_mode == M_edges) {
                if (s.state != GraphHashMemo::node) {
                    if (s.call != _memo.call()) {
                        return 0;   // a final hash of an earlier call: no edge to follow
                    }
                    // an object of the second pass, walked again by _visit
                    // and _component: held again (one the program's code
                    // put in place between the passes the first never met)
                    if (p) {
                        views.hold(p, ops);   // (a kept object part: held where it was kept)
                    }
                    s.state = GraphHashMemo::node;
                    s.hash = _nodes.size();
                    _nodes.push_back(SccNode{v, ops->inner(), 0, 0, Unvisited, 0, 0, 0});
                }
                _edges.push_back(s.hash);
                return 0;
            }
            if (s.state != GraphHashMemo::node) {
                return s.hash;   // a final hash of an earlier call
            }
            const SccNode& n = _nodes[s.hash];
            if (n.low != _inside) {
                return n.a;   // another component's, done: its final hash
            }
            return _round == 0 ? size_t(7) : _round == 1 ? n.a : n.b;
        }

        SGCL_NOINLINE size_t GraphHash::_flat_container(const void* p, const ValueOps* ops, const ValueOps* in) {
            // (the map's keys' text, a type's own text: counted by the caller)
            if (ops->kind == ValueKind::map) {
                // a key's or a value's own text runs the program's code: the
                // open values read again before the value and before the
                // iteration goes on (where the keys' texts are the program's,
                // by core's walk, its test after each key's text and each
                // entry: graph_entries_own)
                const bool keys = graph_keys_run_program(ops);
                struct Ctx {
                    const ValueOps* in;
                    GraphOpen* open;
                    size_t sum;
                    GraphKeys texts;
                } ctx{in, graph_runs_program(in) && !keys ? views.open : nullptr, 0, GraphKeys(_key_texts, keys || classes, p, ops)};
                // a value's own text: core's checked walk, the nodes held
                graph_entries_own(*views.open, p, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->open) [[unlikely]] {
                        x->open->ran();
                        x->open->check();
                    }
                    const size_t k = x->texts.hash(key);
                    x->sum += keyed_pair(k, scalar_hash(v, x->in));
                    if (x->open) [[unlikely]] {
                        x->open->ran();
                        x->open->check();
                    }
                    return true;
                }, graph_runs_program(in) ? GraphWalk::checked : GraphWalk::core);
                return _mix(9, ctx.sum);
            }
            if (graph_runs_program(in) && graph_indexed(ops)) [[unlikely]] {
                // a type's own text runs the program's code, which may shrink
                // the sequence or move what holds it: the open values and the
                // count read again at each element
                size_t h = 11;
                for (size_t i = 0; i < ops->count(p); ++i) {
                    const ValueOps* e = nullptr;
                    h = _mix(h, scalar_hash(ops->element_of(p, i, &e), e));
                    views.open->ran();
                    views.open->check();
                }
                return h;
            }
            const bool set = ops->kind == ValueKind::set;
            struct Ctx {
                const ValueOps* in;
                GraphOpen* open;   // a type's own text: read again before the iteration goes on
                size_t h;
                bool set;
            } ctx{in, graph_runs_program(in) ? views.open : nullptr, set ? size_t(0) : size_t(11), set};
            // a type's own text runs the program's code: core's checked walk
            // (a node container's nodes held, the test after each element);
            // the library's scalars run none: core's walk (package 1560)
            graph_for_each(*views.open, p, ops, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                if (x->set) {
                    x->h += _mix(12, scalar_hash(e, x->in));
                } else {
                    x->h = _mix(x->h, scalar_hash(e, x->in));
                }
                if (x->open) [[unlikely]] {
                    x->open->ran();
                    x->open->check();
                }
                return true;
            }, graph_runs_program(in) ? GraphWalk::checked : GraphWalk::core);
            return set ? _mix(13, ctx.h) : ctx.h;
        }

        bool GraphHash::_begin(const void* p, const ValueOps* ops, size_t& r, bool plain) {
            if (graph_is_object_part(ops)) [[unlikely]] {
                return _object(p, graph_untagged(ops), r);
            }
            if (plain ? _flat_value(p, ops, r) : _flat(p, ops, r)) {
                return false;
            }
            switch (ops->kind) {
                case ValueKind::pointer:
                case ValueKind::optional: {
                    if (!ops->has_value(p)) {
                        r = 6;
                        return false;
                    }
                    const void* v = ops->value(p);
                    const bool memo = ops->kind == ValueKind::pointer;
                    if (memo) {
                        if (!_pointer(p, v, ops, r)) {
                            return false;
                        }
                    }
                    return _wrapped(8, memo, p, ops, v, ops->inner(), r);
                }
                case ValueKind::variant: {
                    const ValueOps* a = nullptr;
                    const void* v = ops->alternative(p, &a);
                    const size_t tag = 10 + ops->index(p);
                    if (!v) {
                        r = _mix(tag, 0);
                        return false;
                    }
                    return _wrapped(tag, false, p, ops, v, a, r);
                }
                default:
                    return _frame(p, ops, r);
            }
        }

        bool GraphHash::_wrapped(size_t tag, bool object, const void* p, const ValueOps* ops, const void* v, const ValueOps* in, size_t& r) {
            GraphOpen& open = *views.open;
            // the wrapped value begun at once, the frame it needs finishing
            // the wrapper too; open while it is walked (DESIGN 1514): an
            // optional's or a variant's value, or, for an object, a barrier
            // over the open values below it (it is held)
            const size_t was = open.size();
            const uint32_t memo = object ? views.types->of(in) + 1 : 0;
            if (object) {
                open.object();
            } else if (graph_reread(in)) {
                if (ops->kind == ValueKind::variant) {
                    open.variant(p, ops, tag - 10, v);
                } else {
                    open.optional(p, ops, v);
                }
            }
            const uint8_t opened = uint8_t(open.size() - was);
            switch (in->kind) {
                case ValueKind::pointer:
                case ValueKind::optional:
                case ValueKind::variant:
                    _wrap(tag, memo, v, in, _cur);   // a wrapper of a wrapper: a frame of its own
                    _frames.top().opened = opened;
                    return true;
                default:
                    break;
            }
            if (_flat(v, in, r) || !_frame(v, in, r)) {
                open.close(opened);
                r = _unwrap(tag, memo, v, r);
                return false;
            }
            Frame& f = _frames.top();
            f.tag = tag;
            f.memo = memo;
            f.v = v;
            f.opened = opened;
            return true;
        }

        bool GraphHash::_pointer(const void* p, const void* v, const ValueOps* ops, size_t& r) {
            _cur = views.root;   // an object: under the call's view alone
            if (classes && _mode != M_nodes && _classed(v, ops, r)) [[unlikely]] {
                return false;
            }
            if (_mode != M_memo) {
                r = _given(p, v, ops);   // the second pass: not walked into
                return false;
            }
            switch (_memo.begin(v, views.types->of(ops->inner()), r)) {
                case GraphHashMemo::done:
                case GraphHashMemo::node:
                    return false;
                case GraphHashMemo::open:
                    r = 7;   // a cycle back into an object being hashed
                    _cycle = true;
                    return false;
                case GraphHashMemo::fresh:
                    if (p) {
                        views.hold(p, ops);   // to the call's end: the memo knows it by its address
                    }
                    break;
            }
            return true;
        }

        SGCL_NOINLINE bool GraphHash::_object(const void* v, const ValueOps* ops, size_t& r) {
            // a pointer element kept past the stack (graph_kept): its object,
            // held where it was kept, walked as the pointer's would be
            if (!v) {
                r = 6;
                return false;
            }
            if (!_pointer(nullptr, v, ops, r)) {
                return false;
            }
            return _wrapped(8, true, nullptr, ops, v, ops->inner(), r);
        }

        size_t GraphHash::_unwrap(size_t tag, uint32_t memo, const void* v, size_t h) {
            if (_mode == M_nodes) [[unlikely]] {
                h = _joined(h);   // (the links of the value it wraps: its own, and its part goes on)
                _placed(_mix(tag, h), false);
            }
            h = _mix(tag, h);
            if (memo) {
                _memo.end(v, memo - 1, h);
            }
            return h;
        }

        SGCL_NOINLINE bool GraphHash::_form(const MapperTable& t, const void* p, const ValueOps* ops, size_t& r) {
            const ValueOps* o = nullptr;
            const ViewLink* here = _cur;
            const ViewLink* below = here;
            const void* v = graph_value_form(views, t, p, ops, o, below);
            views.open->check();   // back into what holds the value: under the open values
            _cur = below;
            size_t h;
            const bool flat = _flat(v, o, h);
            _cur = here;
            if (flat) {
                r = _mix(11, h);
                return false;
            }
            Frame& f = _push(K_list, 11);
            _add_part(v, o, 0, below);
            f.to = _parts.size();
            return true;
        }

        bool GraphHash::_frame(const void* p, const ValueOps* ops, size_t& r) {
            if (const MapperTable* t = graph_form(_cur, ops)) [[unlikely]] {
                return _form(*t, p, ops, r);
            }
            switch (ops->kind) {
                case ValueKind::record:
                    if (_cur && views.formed(p, ops, _cur)) [[unlikely]] {
                        return _gathered(K_list, 11, p, ops, r);   // each field as a part, under the views over it
                    }
                    return _record(p, ops, r);
                case ValueKind::tuple:
                    // its elements in order: parts of the value
                    return _gathered(K_list, 11, p, ops, r);
                default:
                    break;
            }
            if (graph_indexed(ops)) {
                // a vector's, a deque's, a fixed array's elements by index, in order
                Frame& f = _push(K_indexed, 11);
                f.v = p;
                f.in = ops;
                f.over = _cur;
                return true;
            }
            if (!graph_by_calls(_by_places) || views.apart(p, ops, _cur)) {
                return _kept(p, ops, r);   // past the thread's stack, or elements at no place of their own
            }
            r = ops->kind == ValueKind::map ? _map_by_calls(p, ops) : _by_calls(p, ops);   // (a list, a set)
            return false;
        }

        SGCL_NOINLINE bool GraphHash::_kept(const void* p, const ValueOps* ops, size_t& r) {
            const Kind kind = ops->kind == ValueKind::map ? K_map : ops->kind == ValueKind::set ? K_set : K_list;
            std::optional<size_t>* keep_at = nullptr;
            if (kind == K_set && sets && _kept_hash(p, ops, keep_at, r)) [[unlikely]] {
                return false;
            }
            if (keep_at) [[unlikely]] {
                sets->keeping.push_back(keep_at);
            }
            Frame& f = _push(keep_at ? K_set_kept : kind, kind == K_list ? size_t(11) : size_t(0));
            const ViewLink* here = _cur;
            GraphKeys texts(_key_texts, kind == K_map && (graph_keys_run_program(ops) || classes), p, ops);
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                _add_part(k.at, k.ops, kind == K_map ? texts.hash(key) : size_t(0), here);
            };
            graph_keep(views, p, ops, here, views.given != nullptr, keep);   // (with the copies kept for GraphEqual, in its order)
            f.to = _parts.size();
            if (f.from == f.to) {
                r = _folded(f);
                _frames.pop();
                return false;
            }
            return true;
        }

        size_t GraphHash::_folded(const Frame& f) noexcept {
            switch (f.kind) {
                case K_set:
                case K_set_kept:
                    return _mix(13, f.acc);
                case K_map:
                    return _mix(9, f.acc);
                default:
                    return f.acc;
            }
        }

        SGCL_NOINLINE size_t GraphHash::_map_by_calls(const void* p, const ValueOps* ops) {
            struct Ctx {
                GraphHash* h;
                const ValueOps* in;
                const ViewLink* here;
                size_t acc;
                GraphKeys texts;
            } ctx{this, ops->inner(), _cur, 0, GraphKeys(_key_texts, graph_keys_run_program(ops) || classes, p, ops)};
            // the entries in any order: summed with their keys, by core's
            // checked walk (the program's code the values run, and a key's
            // text of the program's: a node map's nodes held, an entry
            // erased meanwhile, by its own key's text too, passed over,
            // the open values' test after each key's text and each entry);
            // where graph_walk_code finds no read of them runs any, core's walk
            graph_entries_own(*views.open, p, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                auto* x = static_cast<Ctx*>(c);
                const size_t k = x->texts.hash(key);
                x->h->_part_begins();
                x->acc += x->h->_part_ends(x->h->_walk(v, x->in, x->here), [k](size_t h) {
                    return keyed_pair(k, h);
                });
                return true;
            }, graph_walk_code(views, p, ops, _cur, false));
            _cur = ctx.here;
            return _mix(9, ctx.acc);
        }

        SGCL_NOINLINE size_t GraphHash::_by_calls(const void* p, const ValueOps* ops) {
            struct Ctx {
                GraphHash* h;
                const ValueOps* in;
                const ViewLink* here;
                size_t acc;
            } ctx{this, ops->inner(), _cur, 0};
            size_t r;
            if (ops->kind == ValueKind::set) {
                std::optional<size_t>* keep = nullptr;
                if (sets && _kept_hash(p, ops, keep, r)) [[unlikely]] {
                    return r;
                }
                // the elements in any order: summed, by core's checked walk
                // (core's walk where graph_walk_code finds no read runs code)
                graph_for_each(*views.open, p, ops, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    x->h->_part_begins();
                    x->acc += x->h->_part_ends(x->h->_walk(e, x->in, x->here), [](size_t h) { return _mix(12, h); });
                    return true;
                }, graph_walk_code(views, p, ops, _cur, false));
                r = _mix(13, ctx.acc);
                if (keep && !_cycle) [[unlikely]] {
                    *keep = r;
                }
            } else {
                // a list's elements in order, by core's checked walk (core's
                // walk where graph_walk_code finds no read runs code)
                ctx.acc = 11;
                graph_for_each(*views.open, p, ops, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    x->h->_part_begins();
                    x->acc = x->h->_part_ends(x->h->_walk(e, x->in, x->here), [x](size_t h) { return _mix(x->acc, h); });
                    return true;
                }, graph_walk_code(views, p, ops, _cur, false));
                r = ctx.acc;
            }
            _cur = ctx.here;
            return r;
        }

        SGCL_NOINLINE bool GraphHash::_kept_hash(const void* p, const ValueOps* ops, std::optional<size_t>*& keep, size_t& r) {
            // only what stays so: no object's hash of a round or under way
            // (the caller's test of _cycle), no set of the program's own
            if (_mode != M_memo || !ops->own_iteration || views.open->passing() || ops->count(p) <= GraphSets::Few) {
                return false;
            }
            GraphSets::Kept* const kept = sets->meet(p, ops, _cur);
            if (!kept) {
                return false;   // met the first time
            }
            if (kept->whole) {
                r = *kept->whole;
                return true;
            }
            keep = &kept->whole;
            return false;
        }

        SGCL_NOINLINE bool GraphHash::_record(const void* p, const ValueOps* ops, size_t& r) {
            GraphOpen& open = *views.open;
            field_list list;
            const MapperTable& fs = graph_table(views, p, ops, _cur, list);
            if (writes_value_form(fs)) [[unlikely]] {
                return _gathered(K_list, 11, p, ops, r);   // its value form's value: its one part
            }
            const size_t n = fs.size();
            size_t acc = 11;
            size_t i = 0;
            for (; i < n; ++i) {
                if (fs[i].flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                    break;   // the rest as parts, through their getters and views
                }
                open.check();   // every field: the record under the open values (DESIGN 1514)
                size_t h;
                if (!_flat_value(fs[i].at(p), fs[i].ops, h)) {
                    break;
                }
                acc = _mix(acc, h);
            }
            if (i == n) {
                r = acc;
                return false;
            }
            Frame& f = _push(K_list, acc);
            f.plain = true;
            for (; i < n; ++i) {
                if (fs[i].flags & NoGet) [[unlikely]] {
                    continue;
                }
                const ValueOps* o = nullptr;
                open.check();
                const void* v = graph_entry(views, fs, fs[i], p, o);
                f.plain &= !(fs[i].flags & Viewed) && o == fs[i].ops;   // (what views.formed was asked for)
                _add_part(v, o, 0, graph_below(views, _cur, fs, fs[i]));
            }
            f.to = _parts.size();
            if (f.from == f.to) {
                _frames.pop();
                r = acc;
                return false;
            }
            return true;
        }

        void GraphHash::_wrap(size_t tag, uint32_t memo, const void* v, const ValueOps* in, const ViewLink* chain) {
            Frame& f = _push(K_wrap, 0);
            f.tag = tag;
            f.memo = memo;
            f.v = v;
            f.in = in;
            f.views = chain;
        }

        auto GraphHash::_push(Kind kind, size_t acc) -> Frame& {
            Frame& f = _frames.push();
            f.kind = kind;
            f.opened = 0;
            f.elem = false;
            f.plain = false;
            f.tag = 0;
            f.acc = acc;
            f.i = 0;
            f.from = f.to = _parts.size();
            return f;
        }

        bool GraphHash::_gathered(Kind kind, size_t acc, const void* p, const ValueOps* ops, size_t& r) {
            Frame* f = nullptr;   // made at the first part that has parts
            const ViewLink* here = _cur;
            graph_parts(views, p, ops, _cur, [&](const GraphPart& part) {
                views.open->check();   // every part: the value under the open values (a leading part's to_json ran)
                size_t h;
                if (!f) {
                    _cur = part.views;
                    const bool flat = _flat(part.value, part.ops, h);
                    _cur = here;
                    if (flat) {
                        acc = _mix(acc, h);
                        return true;
                    }
                    f = &_push(kind, acc);
                }
                _add_part(part.value, part.ops, 0, part.views);
                return true;
            });
            if (!f) {
                r = acc;
                return false;
            }
            f->to = _parts.size();
            return true;
        }

        bool GraphHash::_indexed_step(Frame& f, bool have, size_t& r) {
            GraphOpen& open = *views.open;
            for (;;) {
                if (have) {
                    f.acc = _part_ends(r, [&f](size_t h) { return _mix(f.acc, h); });
                    ++f.i;
                }
                if (f.elem) {
                    open.close(1);   // the element done: nothing reads it again
                    f.elem = false;
                }
                // the open values read again if the program's code ran, the
                // count read again: an element erased or added ahead
                open.check();
                const size_t n = f.in->kind == ValueKind::fixed ? f.in->fixed_count : f.in->count(f.v);
                if (f.i >= n) {
                    r = f.acc;
                    if (f.tag) {
                        r = _unwrap(f.tag, f.memo, f.v, r);
                    }
                    return false;
                }
                const ValueOps* eo = nullptr;
                const void* e = f.in->element_of(f.v, f.i, &eo);
                if (graph_reread(eo)) {
                    // open while it is walked: the program's code there may
                    // move it (DESIGN 1514)
                    open.element(f.v, f.in, f.i, e, n);
                    f.elem = true;
                }
                _cur = f.over;
                _part_begins();
                if (_begin(e, eo, r)) {
                    return true;
                }
                have = true;
            }
        }

        bool GraphHash::_step(Frame& f, bool have, size_t& r) {
            if (f.kind == K_wrap) {
                if (!have) {
                    _cur = f.views;
                    views.open->check();
                    if (_begin(f.v, f.in, r)) {
                        return true;
                    }
                }
                r = _unwrap(f.tag, f.memo, f.v, r);
                return false;
            }
            if (f.kind == K_indexed) {
                return _indexed_step(f, have, r);
            }
            for (;;) {
                if (have) {
                    // a list's and a record's parts in order, a set's and a
                    // map's summed (a map's with its keys), as _by_calls has them
                    if (f.kind == K_set || f.kind == K_set_kept) {
                        f.acc += _part_ends(r, [](size_t h) { return _mix(12, h); });
                    } else if (f.kind == K_map) {
                        f.acc += _part_ends(r, [k = _parts[f.from + f.i].key](size_t h) { return keyed_pair(k, h); });
                    } else {
                        f.acc = _part_ends(r, [&f](size_t h) { return _mix(f.acc, h); });
                    }
                    ++f.i;
                }
                if (f.from + f.i == f.to) {
                    r = _folded(f);
                    if (f.kind == K_set_kept) [[unlikely]] {
                        if (!_cycle) {
                            *sets->keeping.back() = r;
                        }
                        sets->keeping.pop_back();
                    }
                    if (f.tag) {
                        r = _unwrap(f.tag, f.memo, f.v, r);
                    }
                    return false;
                }
                views.open->check();   // the part's place: under the open values
                const GraphHashPart part = _parts[f.from + f.i];
                _cur = _views_of(f.from + f.i);
                _part_begins();
                if (_begin(part.value, part.ops, r, f.plain)) {
                    return true;
                }
                have = true;
            }
        }

        SGCL_NOINLINE void GraphHash::_add_part_views(const ViewLink* views) {
            if (!_viewing) {
                _viewing = true;
                _part_views.assign(_parts.size() - 1, nullptr);   // the parts before: under no view
            }
            _part_views.push_back(views);
        }

        size_t GraphHash::_mix(uint64_t a, uint64_t b) noexcept {
            return keyed_pair(a, b);
        }

        std::atomic<uint64_t> GraphEqual::looked{0};
        std::atomic<uint64_t> GraphEqual::parted{0};

        bool GraphEqual::same(const void* a, const void* b, const ValueOps* ops) {
            return same(a, b, ops, views.root);
        }

        bool GraphEqual::same(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            _by_places = graph_walks_by_places;
            _value = First{a, ops, chain};
            bool r;
            if (!_lasting) [[likely]] {
                // one comparison alone: the first pair here, with no call
                // between (a small value's is some 50 ns whole)
                r = equal(a, b, ops, chain) && (_pending.empty() || _put_off());
            } else {
                r = _same_lasting(a, b, ops, chain);
            }
            if (_turn) [[unlikely]] {
                r = _by_classes(a, b, ops, chain);
            }
            if (_looked && GraphOpen::counting.load(std::memory_order_relaxed)) [[unlikely]] {
                looked.fetch_add(std::exchange(_looked, 0), std::memory_order_relaxed);
            }
            return r;
        }

        void GraphEqual::lasting(const void* a, const void* b, const ValueOps* ops) noexcept {
            _lasting = true;
            _wholes = Wholes{a, b, ops};
        }

        void GraphEqual::part() {
            _by_places = graph_walks_by_places;
            if (!_classes) {
                _again();
                _pairs_met.clear();
                (void)_classify(_wholes.a, _wholes.b, _wholes.ops, views.root, false);
            }
        }

        GraphGiven* GraphEqual::remember() {
            _remember();
            return _given.get();
        }

        bool GraphEqual::alike(const void* x, const void* y, const ValueOps* type) const {
            const uint32_t t = views.types->of(type);
            const uint32_t of_x = _classes->of(x, t);
            return of_x != GraphClasses::None && of_x == _classes->of(y, t);
        }

        bool GraphEqual::_compared(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            if (_lasting) [[unlikely]] {
                return _same_lasting(a, b, ops, chain);
            }
            return equal(a, b, ops, chain) && _put_off();
        }

        bool GraphEqual::_put_off() {
            while (!_pending.empty()) {
                const Pending next = _pending.back();
                _pending.pop_back();
                _leaned = None;
                // a barrier over the open values of a walk this one is nested
                // in (diff_fields' whole values): a test inside reads the 16
                // nearest these objects, not the 16 from that walk's root, and
                // the values under it again once the pair is done if the
                // program's code ran (none open: no barrier)
                const bool barrier = views.open->object();
                const bool same_pair = equal(next.x, next.y, next.ops, views.root);   // two objects: under the call's view alone
                if (barrier) {
                    views.open->close(1);
                }
                if (!same_pair) {
                    return false;
                }
            }
            return true;
        }

        bool GraphEqual::equal(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            const size_t bottom = _frames.size();
            _cur = chain;
            const Call c = _begin(a, b, ops);
            if (c != Call::pushed) {
                return c == Call::yes;
            }
            bool have = false;
            bool r = false;
            for (;;) {
                Frame& f = _frames.top();
                const Call s = _step(f, have, r);
                if (s == Call::pushed) {
                    have = false;
                    continue;
                }
                r = s == Call::yes;
                views.open->close(f.opened + (f.elem ? 2 : 0));
                _drop(f);
                _frames.pop();
                if (_frames.size() == bottom) {
                    return r;
                }
                have = true;
            }
        }

        SGCL_NOINLINE bool GraphEqual::scalar_equal(const void* a, const void* b, const ValueOps* ops) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    return ops->get_bool(a) == ops->get_bool(b);
                case ValueKind::signed_integer:
                case ValueKind::enumeration:
                    return ops->get_int(a) == ops->get_int(b);
                case ValueKind::unsigned_integer:
                    return ops->get_uint(a) == ops->get_uint(b);
                case ValueKind::floating: {
                    const double x = ops->get_double(a), y = ops->get_double(b);
                    return x == y || (std::isnan(x) && std::isnan(y));
                }
                case ValueKind::string:
                case ValueKind::text:
                    return ops->get_text(a) == ops->get_text(b);
                default:
                    return ops->to_json(a) == ops->to_json(b);
            }
        }

        SGCL_NOINLINE bool GraphEqual::program_equal(const void* a, const void* b, const ValueOps* ops, GraphOpen& open) {
            // a's text, the open values read again (b's place lies under
            // them), b's text, read again before the answer is used (it may
            // end the walk with no further step)
            open.ran();
            if (ops->kind == ValueKind::text) {
                const string x = ops->get_text(a);
                open.check();
                open.ran();
                const string y = ops->get_text(b);
                open.check();
                return x == y;
            }
            const auto x = ops->to_json(a);
            open.check();
            open.ran();
            const auto y = ops->to_json(b);
            open.check();
            return x == y;
        }

        auto GraphEqual::_begin(const void* a, const void* b, const ValueOps* ops) -> Call {
            if (graph_is_object_part(ops)) [[unlikely]] {
                return _objects(a, b, graph_untagged(ops));
            }
            uint8_t opened = 0;
            const Call c = _chain(a, b, ops, opened);
            if (opened) [[unlikely]] {
                if (c == Call::pushed) {
                    _frames.top().opened += opened;   // the frame of what they hold closes them
                } else {
                    views.open->close(opened);
                }
            }
            return c;
        }

        auto GraphEqual::_chain(const void* a, const void* b, const ValueOps* ops, uint8_t& opened) -> Call {
            GraphOpen& open = *views.open;
            for (;;) {
                if (_cur && ops->kind != ValueKind::record && find_view(_cur, ops) && _formed_pair(a, b, ops)) [[unlikely]] {
                    continue;   // the values a form gives, in a, b and ops
                }
                if (graph_leaf(ops)) {
                    if (graph_runs_program(ops)) [[unlikely]] {
                        return program_equal(a, b, ops, open) ? Call::yes : Call::no;   // the two sides read apart
                    }
                    return scalar_equal(a, b, ops) ? Call::yes : Call::no;   // out of line: the walk's own work small
                }
                switch (ops->kind) {
                    case ValueKind::pointer:
                        return _pointer(a, b, ops);
                    case ValueKind::optional: {
                        const bool ha = ops->has_value(a), hb = ops->has_value(b);
                        if (ha != hb) {
                            return Call::no;
                        }
                        if (!ha) {
                            return Call::yes;
                        }
                        const void* va = ops->value(a);
                        const void* vb = ops->value(b);
                        if (graph_reread_pair(_cur, ops->inner())) {
                            // open while what they hold is compared (DESIGN 1514)
                            open.optional(a, ops, va);
                            open.optional(b, ops, vb);
                            opened += 2;
                        }
                        a = va;
                        b = vb;
                        ops = ops->inner();
                        continue;
                    }
                    case ValueKind::variant: {
                        const size_t index = ops->index(a);
                        if (index != ops->index(b)) {
                            return Call::no;
                        }
                        const ValueOps* x = nullptr;
                        const ValueOps* y = nullptr;
                        const void* va = ops->alternative(a, &x);
                        const void* vb = ops->alternative(b, &y);
                        if (!va) {
                            return Call::yes;   // both valueless (the same index): equal, as deep_hash has them
                        }
                        if (graph_reread_pair(_cur, x)) {
                            open.variant(a, ops, index, va);
                            open.variant(b, ops, index, vb);
                            opened += 2;
                        }
                        a = va;
                        b = vb;
                        ops = x;
                        continue;
                    }
                    case ValueKind::set:
                        return _set(a, b, ops);
                    case ValueKind::map:
                        return _map(a, b, ops);
                    case ValueKind::record: {
                        const Call c = _record(a, b, ops);
                        if (c != Call::tail) {
                            return c;
                        }
                        continue;   // the last field, in a, b and ops
                    }
                    default:
                        return _parts(a, b, ops);
                }
            }
        }

        SGCL_NOINLINE bool GraphEqual::_formed_pair(const void*& a, const void*& b, const ValueOps*& ops) {
            const MapperTable* t = graph_form(_cur, ops);
            if (!t) {
                return false;
            }
            const ValueOps* o = nullptr;
            const ViewLink* below = _cur;
            const ViewLink* below_b = _cur;
            const void* va = graph_value_form(views, *t, a, ops, o, below);
            views.open->check();   // b's place: under the open values a's value form may have moved
            b = graph_value_form(views, *t, b, ops, o, below_b);
            views.open->check();
            a = va;
            ops = o;
            _cur = below;
            return true;
        }

        auto GraphEqual::_pointer(const void* a, const void* b, const ValueOps* ops) -> Call {
            const bool ha = ops->has_value(a), hb = ops->has_value(b);
            if (ha != hb) {
                return Call::no;
            }
            if (!ha) {
                return Call::yes;
            }
            return _pair(a, b, ops->value(a), ops->value(b), ops);
        }

        SGCL_NOINLINE auto GraphEqual::_objects(const void* x, const void* y, const ValueOps* ops) -> Call {
            if (!x || !y) {
                return !x && !y ? Call::yes : Call::no;
            }
            return _pair(nullptr, nullptr, x, y, ops);
        }

        auto GraphEqual::_pair(const void* pa, const void* pb, const void* x, const void* y, const ValueOps* ops) -> Call {
            if (x == y) {
                return Call::yes;
            }
            size_t self = 0;
            const uint32_t type = views.types->of(ops->inner());
            if (_classes) [[unlikely]] {
                const uint32_t of_x = _classes->of(x, type), of_y = _classes->of(y, type);
                if (of_x != GraphClasses::None && of_y != GraphClasses::None) {
                    return of_x == of_y ? Call::yes : Call::no;
                }
                _unclassed = true;
            }
            switch (_assume(pa, pb, x, y, type, ops, self)) {
                case Decided::equal:
                    return Call::yes;
                case Decided::unequal:
                    return Call::no;
                case Decided::open:
                    break;
            }
            Frame& f = _push(K_pointer, x, y, ops->inner());
            f.views = views.root;   // two objects: under the call's view alone
            f.opened = views.open->object() ? 1 : 0;   // held: the open values below not read again inside
            f.self = self;
            f.type = type;
            f.outer = _leaned;
            f.mark = size_t(_met_while);
            _leaned = None;
            return Call::pushed;
        }

        SGCL_NOINLINE auto GraphEqual::_record(const void*& a, const void*& b, const ValueOps*& ops) -> Call {
            GraphOpen& open = *views.open;
            field_list la, lb;
            const MapperTable& fa = graph_table(views, a, ops, _cur, la);
            open.check();
            const MapperTable& fb = graph_table(views, b, ops, _cur, lb);
            open.check();
            const size_t n = fa.size();
            if (n != fb.size()) {
                return Call::no;
            }
            if (writes_value_form(fa) || fa.accessors || fb.accessors) [[unlikely]] {
                return _viewed(a, b, ops, fa, fb);   // values of getters, views, value forms
            }
            size_t i = 0;
            const size_t plain = _cur && views.formed(a, ops, _cur) ? 0 : n;   // numbers, texts under the call's value form: each pair begun apart
            for (; i < plain; ++i) {
                const ValueOps* e = fa[i].ops;
                open.check();   // every field: the records under the open values (DESIGN 1514)
                if (graph_leaf(e)) {
                    if (graph_runs_program(e) ? !program_equal(fa[i].at(a), fb[i].at(b), e, open) : !scalar_equal(fa[i].at(a), fb[i].at(b), e)) {
                        return Call::no;
                    }
                } else if (_leaves(e)) {
                    if (!_leaves_equal(fa[i].at(a), fb[i].at(b), e)) {
                        return Call::no;
                    }
                } else {
                    break;
                }
            }
            if (i == n) {
                return Call::yes;
            }
            open.check();
            if (i + 1 == n) {
                const void* na = fa[i].at(a);
                const void* nb = fb[i].at(b);
                ops = fa[i].ops;
                a = na;
                b = nb;
                return Call::tail;   // the views over it _cur's: a default table has no views of entries
            }
            const size_t m = _pairs.size();
            const ViewLink* views_here = _cur;
            Frame& f = _push(K_pairs, a, b, ops);
            f.m_pairs = m;
            for (; i < n; ++i) {
                _pairs.push_back(GraphPair{fa[i].at(a), fb[i].at(b), fa[i].ops, views_here});
            }
            f.n = _pairs.size() - m;
            return Call::pushed;
        }

        SGCL_NOINLINE auto GraphEqual::_viewed(const void* a, const void* b, const ValueOps* ops, const MapperTable& fa, const MapperTable& fb) -> Call {
            const ViewLink* here = _cur;
            const size_t m = _pairs.size();
            if (writes_value_form(fa)) {
                const ValueOps* oa = nullptr;
                const ValueOps* ob = nullptr;
                const ViewLink* below = here;
                const ViewLink* below_b = here;
                const void* va = graph_value_form(views, fa, a, ops, oa, below);
                views.open->check();
                const void* vb = graph_value_form(views, fb, b, ops, ob, below_b);
                views.open->check();
                Frame& f = _push(K_pairs, a, b, ops);
                f.m_pairs = m;
                _pairs.push_back(GraphPair{va, vb, oa, below});
                f.n = 1;
                return Call::pushed;
            }
            Frame& f = _push(K_pairs, a, b, ops);
            f.m_pairs = m;
            for (size_t i = 0; i < fa.size(); ++i) {
                if (fa[i].flags & NoGet) {
                    continue;   // a mapper's write-only entry: no value
                }
                const ValueOps* oa = nullptr;
                const ValueOps* ob = nullptr;
                views.open->check();   // every field: the records under the open values (DESIGN 1514)
                const void* va = graph_entry(views, fa, fa[i], a, oa);
                views.open->check();
                const void* vb = graph_entry(views, fb, fb[i], b, ob);
                _pairs.push_back(GraphPair{va, vb, oa, graph_below(views, here, fa, fa[i])});
            }
            f.n = _pairs.size() - m;
            return Call::pushed;
        }

        bool GraphEqual::_leaves_equal(const void* a, const void* b, const ValueOps* ops) {
            const size_t n = ops->count(a);
            if (n != ops->count(b)) {
                return false;
            }
            // a type of its own text or JSON runs the program's code, which
            // may shrink either sequence or move what holds them: the pair
            // open while it is compared (the first side's code may move the
            // second's element, or its own, which either side's text reads
            // after; DESIGN 1504, 1514). The comparison ends with the open
            // values read again, the pair's counts among them at any depth
            // (the pair and what holds it are the newest open values, which
            // every test reads: GraphOpen::Newest), so the next element's
            // place needs no test of its own: a count changed there has
            // thrown
            const bool again = graph_runs_program(ops->inner());
            for (size_t i = 0; i < n; ++i) {
                const ValueOps* e = nullptr;
                if (again) [[unlikely]] {
                    GraphOpen& open = *views.open;
                    const void* x = ops->element_of(a, i, &e);
                    const void* y = ops->element_of(b, i, &e);
                    open.element(a, ops, i, x, n);
                    open.element(b, ops, i, y, n);
                    const bool same = program_equal(x, y, e, open);
                    open.close(2);
                    if (!same) {
                        return false;
                    }
                    continue;
                }
                const void* x = ops->element_of(a, i, &e);
                const void* y = ops->element_of(b, i, &e);
                if (!scalar_equal(x, y, e)) {
                    return false;
                }
            }
            return true;
        }

        SGCL_NOINLINE auto GraphEqual::_map(const void* a, const void* b, const ValueOps* ops) -> Call {
            const size_t n = ops->count(a);
            if (n != ops->count(b)) {
                return Call::no;
            }
            if (!graph_by_calls(_by_places) || views.apart(a, b, ops, _cur)) {
                return _kept(a, b, ops);
            }
            // b's entries in order of their keys' texts, kept (a value by
            // value by its place: the stated limit), or core's copies of them
            // where they have no place; a's inside its own iteration, each
            // found among b's by its key's text (the first of that text not
            // taken)
            const size_t me = _entries.size(), mk = _keys.size(), mu = _used.size();
            MapWalk w{this, a, ops, _cur, me, mu, 0, true};
            if (graph_entries_copied(*views.open, b, ops)) [[unlikely]] {
                graph_with_entries(*views.open, b, ops, &w, [](void* c, std::string_view key, const void* v) {
                    GraphEqual& g = *static_cast<MapWalk*>(c)->g;
                    g._entries.push_back(GraphKey{g._keys.size(), key.size(), v});
                    g._keys.append(key);
                    return true;
                }, [](void* c) {
                    auto* x = static_cast<MapWalk*>(c);
                    x->g->_map_entries(*x);
                });
            } else {
                _kept_entries_of(b, ops);
                _map_entries(w);
            }
            _entries.resize(me);
            _keys.resize(mk);
            _used.resize(mu);
            _cur = w.here;
            return w.ok ? Call::yes : Call::no;
        }

        void GraphEqual::_map_entries(MapWalk& w) {
            w.nb = _entries.size() - w.me;
            for (size_t j = 0; j < w.nb; ++j) {
                _used.push_back(0);
            }
            // a's by core's checked walk in its own order (each value compared
            // runs the program's code: a node map's nodes held, an entry
            // erased meanwhile passed over, the open values' test after each
            // key's text of the program's and each entry; package 1560);
            // where graph_walk_code finds no read of a's or b's values runs
            // any (b's of the same type, read by the same table), core's walk
            graph_entries_own(*views.open, w.a, w.ops, &w, [](void* c, std::string_view key, const void* v) {
                auto* x = static_cast<MapWalk*>(c);
                GraphEqual& g = *x->g;
                g.views.open->check();
                const std::string_view keys(g._keys);
                size_t lo = 0, hi = x->nb;
                while (lo < hi) {
                    const size_t mid = lo + (hi - lo) / 2;
                    const GraphKey k = g._entries[x->me + mid];
                    if (keys.substr(k.at, k.len) < key) {
                        lo = mid + 1;
                    } else {
                        hi = mid;
                    }
                }
                for (; lo < x->nb; ++lo) {
                    const GraphKey k = g._entries[x->me + lo];
                    if (keys.substr(k.at, k.len) != key) {
                        break;
                    }
                    if (!g._used[x->mu + lo]) {
                        g._used[x->mu + lo] = 1;
                        const GraphKeptPart kv = graph_kept(g.views, v, x->ops->inner());
                        if (!g.equal(kv.at, k.value, kv.ops, x->here)) {
                            x->ok = false;
                        }
                        g.views.open->check();   // back into the iteration: the map under the open values
                        return x->ok;
                    }
                }
                x->ok = false;   // no entry of b with its key
                return false;
            }, graph_walk_code(views, w.a, w.ops, w.here, false));
        }

        SGCL_NOINLINE auto GraphEqual::_parts(const void* a, const void* b, const ValueOps* ops) -> Call {
            if (graph_indexed(ops)) {
                // the elements side by side, by their indexes
                if (graph_leaf(ops->inner()) && !graph_form(_cur, ops->inner())) {
                    return _leaves_equal(a, b, ops) ? Call::yes : Call::no;
                }
                const size_t n = ops->count(a);
                if (n != ops->count(b)) {
                    return Call::no;
                }
                if (n == 0) {
                    return Call::yes;
                }
                Frame& f = _push(K_indexed, a, b, ops);
                f.n = n;
                return Call::pushed;
            }
            if (ops->kind == ValueKind::tuple) {
                // the elements in order: parts of the values
                sgcl::detail::SmallVector<GraphPart, 16> x, y;
                graph_gather(views, a, ops, _cur, x);
                graph_gather(views, b, ops, _cur, y);
                const size_t m = _pairs.size();
                Frame& f = _push(K_pairs, a, b, ops);
                f.m_pairs = m;
                for (size_t i = 0; i < x.size(); ++i) {
                    _pairs.push_back(GraphPair{x[i].value, y[i].value, x[i].ops, x[i].views});
                }
                f.n = x.size();
                return Call::pushed;
            }
            // a list: b's elements by their places, a's inside its own
            // iteration, each compared with b's of its place by a call
            const size_t n = ops->count(a);
            if (n != ops->count(b)) {
                return Call::no;
            }
            if (!graph_by_calls(_by_places) || views.apart(a, b, ops, _cur)) {
                return _kept(a, b, ops);
            }
            const size_t me = _elems.size();
            _kept_elements_of(b, ops);
            struct Ctx {
                GraphEqual* g;
                const ValueOps* in;
                const ViewLink* here;
                size_t me, nb, i;
                bool ok;
            } ctx{this, ops->inner(), _cur, me, _elems.size() - me, 0, true};
            // a's by core's checked walk (a list's nodes held, an element
            // erased meanwhile passed over, the open values' test after each);
            // where graph_walk_code finds no read of a's or b's elements runs
            // any, core's walk
            graph_for_each(*views.open, a, ops, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                if (x->i >= x->nb) {
                    x->ok = false;
                    return false;
                }
                const GraphKeptPart k = graph_kept(x->g->views, e, x->in);
                if (!x->g->equal(k.at, x->g->_elems[x->me + x->i], k.ops, x->here)) {
                    x->ok = false;
                    return false;
                }
                ++x->i;
                x->g->views.open->check();   // back into the iteration: the list under the open values
                return true;
            }, graph_walk_code(views, a, ops, _cur, false));
            const bool ok = ctx.ok && ctx.i == ctx.nb;
            _elems.resize(me);
            _cur = ctx.here;
            return ok ? Call::yes : Call::no;
        }

        SGCL_NOINLINE auto GraphEqual::_set(const void* a, const void* b, const ValueOps* ops) -> Call {
            const size_t n = ops->count(a);
            if (n != ops->count(b)) {
                return Call::no;
            }
            if (!graph_by_calls(_by_places) || views.apart(a, b, ops, _cur)) {
                return _kept(a, b, ops);
            }
            const size_t me = _elems.size();
            _kept_elements_of(b, ops);
            const GraphWalk walk = graph_walk_code(views, a, ops, _cur, false);
            SetWalk w{this, _set_begin(me, graph_part_ops(ops->inner()), a, b, ops), true};
            if (walk != GraphWalk::core && (ops->elements_by_value || (walk == GraphWalk::gathered && graph_leaf(ops->inner())))) [[unlikely]] {
                // elements a walk gives at no place of their own (a
                // temporary, the one scratch of std's numbers and texts
                // under a value form): a's kept as copies too, read once
                const size_t ma = _elems.size();
                _kept_elements_of(a, ops);
                const size_t na = _elems.size() - ma;
                for (size_t i = 0; w.ok && i < na; ++i) {
                    _match(w, _elems[ma + i]);
                    views.open->check();
                }
                w.ok = w.ok && na == w.m.nb;
            } else {
                // a's by core's checked walk (a set's nodes held, an element erased
                // meanwhile passed over, the open values' test after each); a set
                // under the program's order or hash (a set of records always)
                // answers calls_program, which speaks of its inserts too, so only
                // a set of the library's scalars takes core's walk (b's elements
                // are matched by this tool's own deep_hash, never the set's)
                graph_for_each(*views.open, a, ops, &w, [](void* c, const void* e) {
                    auto* x = static_cast<SetWalk*>(c);
                    GraphEqual& g = *x->g;
                    // a pointer element by its object, held (m.in its kept operations)
                    const bool more = g._match(*x, graph_is_object_part(x->m.in) ? graph_kept(g.views, e, graph_untagged(x->m.in)).at : e);
                    g.views.open->check();   // back into the iteration: the set under the open values
                    return more;
                }, walk);
            }
            _set_end(w.m);
            _elems.resize(me);
            _cur = w.m.here;
            return w.ok ? Call::yes : Call::no;
        }

        auto GraphEqual::_set_begin(size_t elems, const ValueOps* in, const void* a, const void* b, const ValueOps* ops) -> SetMatch {
            const size_t nb = _elems.size() - elems;
            SetMatch m{.in = in, .here = _cur, .elems = elems, .used = _used.size(), .hashes = _large ? _large->hashes.size() : 0, .nb = nb, .large = nb > GraphSets::Few};
            _matched += nb;
            for (size_t j = 0; j <= nb; ++j) {
                _used.push_back(j);
            }
            if (m.large) {
                // one hasher for the call: an object hashed once, and the
                // elements of a set met again not at all (GraphSets); under
                // the views in force here (given with each; the call's are
                // the hasher's)
                if (!_large) {
                    _large.reset(new GraphSets);
                }
                GraphHash& h = _hash_of();
                const bool known = !views.open->passing();   // (sets at places others take after them are none met again)
                GraphSets::Kept* const of_b = known ? _large->meet(b, ops, _cur) : nullptr;
                if (of_b && of_b->elements.capacity() < nb) {
                    of_b->elements.reserve(nb);
                }
                _large->bits = graph_class_hash_bits < 64 ? (size_t(1) << graph_class_hash_bits) - 1 : SIZE_MAX;
                _large->hashes.resize(m.hashes + 2 * nb + 1);
                size_t* const hashes = _large->hashes.data() + m.hashes;
                auto& sorted = _large->sorted;
                size_t* const at = hashes + nb;   // where each part of the hashes' range begins, one an element
                sorted.clear();
                for (size_t j = 0; j < nb; ++j) {
                    const void* const e = _elems[elems + j];
                    sorted.emplace_back(of_b ? _kept_hash(of_b->elements, j, e, in, m.here) : h.hash(e, in, m.here) & _large->bits, e);
                    ++at[_set_part(sorted[j].first, nb)];
                }
                size_t sum = 0;
                for (size_t p = 0; p <= nb; ++p) {
                    sum += at[p];
                    at[p] = sum;   // its end, down to its beginning below
                }
                for (size_t j = nb; j > 0; --j) {
                    const auto& [hash, e] = sorted[j - 1];
                    const size_t i = --at[_set_part(hash, nb)];
                    hashes[i] = hash;
                    _elems[elems + i] = e;
                }
                for (size_t p = 0; p < nb; ++p) {
                    _set_order(hashes, &_elems[elems], at[p], at[p + 1]);
                }
                if (GraphSets::Kept* const of_a = known ? _large->meet(a, ops, _cur) : nullptr) {
                    m.kept = &of_a->elements;
                }
            }
            return m;
        }

        SGCL_NOINLINE size_t GraphEqual::_kept_hash(std::vector<size_t>& kept, size_t i, const void* e, const ValueOps* in, const ViewLink* here) {
            if (i < kept.size()) {
                return kept[i];
            }
            const size_t h = _hasher->hash(e, in, here) & _large->bits;
            if (i == kept.size()) {
                kept.push_back(h);
            }
            return h;
        }

        void GraphEqual::_forget_hashes() noexcept {
            _hasher.reset();
            if (_large) {
                _large->forget();
            }
        }

        void GraphEqual::SetsEnd::operator()(GraphSets* s) const noexcept {
            delete s;
        }

        void GraphEqual::_set_order(size_t* hashes, const void** elems, size_t from, size_t to) {
            if (to - from > 16) [[unlikely]] {
                auto& sorted = _large->sorted;
                sorted.clear();   // many of one hash, as a rule: equal ones
                for (size_t i = from; i < to; ++i) {
                    sorted.emplace_back(hashes[i], elems[i]);
                }
                std::sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
                for (size_t i = from; i < to; ++i) {
                    hashes[i] = sorted[i - from].first;
                    elems[i] = sorted[i - from].second;
                }
                return;
            }
            for (size_t i = from + 1; i < to; ++i) {
                for (size_t k = i; k > from && hashes[k] < hashes[k - 1]; --k) {
                    std::swap(hashes[k], hashes[k - 1]);
                    std::swap(elems[k], elems[k - 1]);
                }
            }
        }

        void GraphEqual::_set_end(const SetMatch& m) noexcept {
            _used.resize(m.used);
            if (m.large) {
                _large->hashes.resize(m.hashes);
            }
        }

        void GraphEqual::_set_element(SetMatch& m, const void* x) {
            m.stage = SetMatch::free;
            size_t from = 0;
            if (m.large) {
                m.hash = m.kept ? _kept_hash(*m.kept, m.i++, x, m.in, m.here) : _hasher->hash(x, m.in, m.here) & _large->bits;
                m.stage = SetMatch::alike;
                const size_t* h = _large->hashes.data() + m.hashes;
                const size_t* at = h + m.nb + _set_part(m.hash, m.nb);
                from = size_t(std::lower_bound(h + at[0], h + at[1], m.hash) - h);
            }
            m.j = _free(m, from);
        }

        bool GraphEqual::_set_next(SetMatch& m) {
            const size_t* h = m.large ? _large->hashes.data() + m.hashes : nullptr;
            if (m.stage == SetMatch::alike && (m.j == m.nb || h[m.j] != m.hash)) {
                m.stage = SetMatch::free;
                m.j = _free(m, 0);
            }
            if (m.stage == SetMatch::free) {
                while (m.large && m.j < m.nb && h[m.j] == m.hash) {
                    m.j = _free(m, m.j + 1);   // unequal before
                }
                if (m.j == m.nb) {
                    if (!m.doubtful) {
                        return false;
                    }
                    m.stage = SetMatch::taken;
                    m.j = 0;
                }
            }
            if (m.stage == SetMatch::taken) {
                while (m.j < m.nb && _used[m.used + m.j] == m.j) {
                    ++m.j;
                }
                if (m.j == m.nb) {
                    return false;
                }
            }
            m.met = _unsettled_met();
            m.tried = _try();
            ++_looked;
            return true;
        }

        bool GraphEqual::_set_answer(SetMatch& m, bool same) {
            _tried(m.tried, same);
            if (_turn) [[unlikely]] {
                return false;
            }
            if (!same) {
                m.j = m.stage == SetMatch::taken ? m.j + 1 : _free(m, m.j + 1);
                return false;
            }
            if (m.stage == SetMatch::taken) {
                _turn = true;   // the one that took it may have another
                return false;
            }
            _set_take(m, m.j, m.met);
            m.stage = SetMatch::none;
            return true;
        }

        bool GraphEqual::_match(SetWalk& w, const void* x) {
            SetMatch& m = w.m;
            if (!m.large) {
                // a few: each free one in turn, as the steps below have them,
                // in a loop of its own (a tree of sets of four: 5 % of
                // deep_equal in the steps)
                for (size_t j = _free(m, 0); j < m.nb; j = _free(m, j + 1)) {
                    const size_t met = _unsettled_met();
                    const Tried tried = _try();
                    ++_looked;
                    const bool same = equal(x, _elems[m.elems + j], m.in, m.here);
                    _tried(tried, same);
                    if (_turn) [[unlikely]] {
                        break;
                    }
                    if (same) {
                        _set_take(m, j, met);
                        return true;
                    }
                    views.open->check();   // x read again: under the open values
                }
                if (!m.doubtful || _turn) {
                    w.ok = false;
                    return false;
                }
                m.stage = SetMatch::taken;
                m.j = 0;
            } else {
                _set_element(m, x);
            }
            while (!_turn && _set_next(m)) {
                views.open->check();
                if (_set_answer(m, equal(x, _elems[m.elems + m.j], m.in, m.here))) {
                    return true;
                }
            }
            w.ok = false;
            return false;
        }

        auto GraphEqual::_step(Frame& f, bool have, bool r) -> Call {
            if (f.kind == K_pointer) {
                if (!have) {
                    _cur = f.views;
                    views.open->check();
                    const Call c = _begin(f.a, f.b, f.ops);
                    if (c == Call::pushed) {
                        return c;
                    }
                    r = c == Call::yes;
                }
                _settle(f, r);
                return r ? Call::yes : Call::no;
            }
            if (f.kind == K_set) {
                return _set_step(f, have, r);
            }
            for (;;) {
                if (have) {
                    if (!r) {
                        return Call::no;
                    }
                    ++f.i;
                    have = false;
                }
                if (f.elem) {
                    views.open->close(2);   // the elements done: nothing reads them again
                    f.elem = false;
                }
                if (f.i == f.n) {
                    return Call::yes;
                }
                views.open->check();   // the parts' places: under the open values (DESIGN 1514)
                const void* x;
                const void* y;
                const ValueOps* e = nullptr;
                _cur = f.views;
                if (f.kind == K_pairs) {
                    const GraphPair p = _pairs[f.m_pairs + f.i];
                    x = p.a;
                    y = p.b;
                    e = p.ops;
                    _cur = p.views;
                } else if (f.kind == K_map) {
                    const GraphKey kx = _entries[f.m_entries + f.i];
                    const GraphKey ky = _entries[f.m_entries + f.n + f.i];
                    if (std::string_view(_keys).substr(kx.at, kx.len) != std::string_view(_keys).substr(ky.at, ky.len)) {
                        return Call::no;
                    }
                    x = kx.value;
                    y = ky.value;
                    e = graph_part_ops(f.ops->inner());
                } else {
                    if (f.ops->kind != ValueKind::fixed) {
                        // the counts read again: the program's code may have shrunk either
                        const size_t na = f.ops->count(f.a), nb = f.ops->count(f.b);
                        if (f.i >= na || f.i >= nb) [[unlikely]] {
                            return na == nb ? Call::yes : Call::no;
                        }
                    }
                    x = f.ops->element_of(f.a, f.i, &e);
                    y = f.ops->element_of(f.b, f.i, &e);
                    if (graph_reread_pair(f.views, e)) {
                        // open while they are compared: the program's code
                        // there may move them
                        const size_t n = f.ops->kind == ValueKind::fixed ? f.ops->fixed_count : f.ops->count(f.a);
                        views.open->element(f.a, f.ops, f.i, x, n);
                        views.open->element(f.b, f.ops, f.i, y, f.ops->kind == ValueKind::fixed ? n : f.ops->count(f.b));
                        f.elem = true;
                    }
                }
                const Call c = _begin(x, y, e);
                if (c == Call::pushed) {
                    return c;
                }
                have = true;
                r = c == Call::yes;
            }
        }

        SGCL_NOINLINE auto GraphEqual::_assume(const void* pa, const void* pb, const void* x, const void* y, uint32_t type, const ValueOps* ops, size_t& self)
            -> Decided {
            self = _log.size();
            bool fresh;
            const size_t at = _pairs_met.emplace(x, y, type, _word(K_open, self), fresh);
            if (!fresh) {
                // a pair shown unequal stays unequal, compared no more from
                // the other paths that reach it. Any other is equal unless
                // shown otherwise, and the answer under way leans on it
                const uint64_t word = _pairs_met.word(at);
                const size_t v = size_t(word >> 2);
                switch (Known(word & 3)) {
                    case K_unequal:
                        return Decided::unequal;
                    case K_open:
                        ++_met_open;
                        _leaned = std::min(_leaned, v);
                        break;
                    case K_while:
                        ++_met_while;
                        _groups.back().low = std::min(_groups.back().low, v);
                        break;
                    case K_equal:
                        break;
                }
                return Decided::equal;
            }
            if (++_opened >= _weighed_at) [[unlikely]] {
                _weigh();
                if (_turn) {
                    _pairs_met.erase(at);   // not begun
                    return Decided::unequal;
                }
            }
            if (views.gave && !_given) [[unlikely]] {
                bool due = false;
                if (!_trying) {
                    ++_standing;
                    due = _firsts.meet(x, nullptr, type);
                } else if (const LogEntry p = std::exchange(_childless, LogEntry{x, y, type}); p.x) {
                    ++_standing;
                    due = _firsts.meet(p.x, p.y, p.type);
                }
                if (!due && _opened >= _read_at) [[unlikely]] {
                    if (pa) {
                        views.hold(pa, ops);   // the program's code runs
                        views.hold(pb, ops);
                    }
                    due = _outgrown();
                    views.open->check();
                } else if (due) {
                    due = _masked();
                }
                if (due) [[unlikely]] {
                    _turn = _anew = true;
                    _pairs_met.erase(at);   // not begun
                    return Decided::unequal;
                }
            }
            // met the first time: both objects held to the call's end (the
            // pair tables know them by their addresses, the list of pairs put
            // off keeps their places)
            if (pa) {
                views.hold(pa, ops);   // (kept objects: held where they were kept)
                views.hold(pb, ops);
            }
            if (_trying == 0) {
                // outside a set's tentative match every part
                // must be equal and the first one that is not
                // ends the answer: the pair's objects compared
                // after, from a list (same()), not inside this
                // comparison. Until then it stands as equal: with one
                // comparison alone the answer is no, were it unequal,
                // whatever was found meanwhile; else while this group does
                _pairs_met.set(at, _lasting ? _word(K_while, _groups.back().number) : _word(K_equal, 0));
                _pending.push_back(Pending{x, y, ops->inner(), type});
                return Decided::equal;
            }
            _log.push_back(LogEntry{x, y, type});
            return Decided::open;
        }

        SGCL_NOINLINE void GraphEqual::_settle(const Frame& f, bool same) {
            if (_turn) [[unlikely]] {
                return;   // no answer
            }
            _childless.x = nullptr;
            const size_t leaned = _leaned;
            _leaned = std::min(f.outer, leaned);
            const size_t at = _pairs_met.find(f.a, f.b, f.type);
            assert(at != GraphPairTable::npos);
            if (!same) {
                _pairs_met.set(at, _word(K_unequal, 0));
                _refuted = true;   // what is compared now fails with it, up to the candidate it lies in (_tried)
            } else if (leaned < f.self) {
                _pairs_met.set(at, _word(K_open, leaned));   // equal while the older pair under way is
            } else {
                _pairs_met.set(at, _settled_word(f.mark));
            }
        }

        void GraphEqual::_tried(const Tried& tried, bool same) {
            const size_t mark = tried.mark;
            // a candidate that failed with no pair unequal in it (but inside
            // candidates of its own, which took back what leaned on those):
            // what it found equal rests on no false pair, and stays
            const bool kept = same || !_refuted;
            _refuted = false;
            const bool outermost = --_trying == 0;
            if (_turn) [[unlikely]] {
                return;
            }
            if (!same) {
                _standing = tried.standing;
                if (++_failed > 8 * _matched + FirstWeighed && (!_classes || _unclassed)) [[unlikely]] {
                    _turn = true;   // elements equal that hash apart, or unequal that hash alike (by the classes these are compared to the end)
                    return;
                }
            }
            if (_log.size() == mark || (kept && !outermost)) {
                return;   // (an element without an object in it logged none)
            }
            _take_back(mark, kept);
        }

        SGCL_NOINLINE void GraphEqual::_take_back(size_t mark, bool kept) {
            const uint64_t word = _settled_word(size_t(_before));
            for (size_t k = mark; k < _log.size(); ++k) {
                const size_t at = _pairs_met.find(_log[k].x, _log[k].y, _log[k].type);
                assert(at != GraphPairTable::npos);
                const uint64_t w = _pairs_met.word(at);
                const Known known = Known(w & 3);
                if (kept) {
                    if (known == K_open) {
                        _pairs_met.set(at, word);
                    }
                } else if (known == K_open || known == K_while) {
                    _pairs_met.erase(at);
                }
            }
            if (!kept || Known(word & 3) == K_equal) {
                _log.resize(mark);
            }
        }

        GraphHash& GraphEqual::_hash_of() {
            if (!_hasher) {
                _hasher = std::make_unique<GraphHash>(_held);
                _hasher->views.inherit(views);
                _hasher->classes = _classes.get();
                _hasher->sets = _large.get();
            }
            return *_hasher;
        }

        uint64_t GraphEqual::_settled_word(size_t met_while) const noexcept {
            return met_while == size_t(_met_while) ? _word(K_equal, 0) : _word(K_while, _groups.back().number);
        }

        void GraphEqual::_settle_group(size_t from) {
            for (size_t k = from; k < _log.size(); ++k) {
                _pairs_met.set(_pairs_met.find(_log[k].x, _log[k].y, _log[k].type), _word(K_equal, 0));
            }
            _log.resize(from);
        }

        void GraphEqual::_forget() {
            auto drop = [this](const auto& e) {
                const size_t at = _pairs_met.find(e.x, e.y, e.type);
                if (at != GraphPairTable::npos && Known(_pairs_met.word(at) & 3) < K_equal) {
                    _pairs_met.erase(at);
                }
            };
            for (const LogEntry& e : _log) {
                drop(e);
            }
            for (const Pending& e : _pending) {
                drop(e);
            }
            _log.clear();
            _pending.clear();
        }

        SGCL_NOINLINE bool GraphEqual::_same_lasting(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            _leaned = None;
            _groups.clear();
            _groups.push_back(Group{0, ++_number, None, 0});   // the values themselves: the group of all
            bool same = equal(a, b, ops, chain);
            while (same) {
                while (_groups.size() > 1 && _pending.size() <= _groups.back().at) {
                    const Group done = _groups.back();
                    _groups.pop_back();
                    if (done.low >= done.number) {
                        _settle_group(done.from);
                    } else {
                        _groups.back().low = std::min(_groups.back().low, done.low);
                    }
                }
                if (_pending.empty()) {
                    _settle_group(0);   // nothing left open: all equal
                    return true;
                }
                const Pending next = _pending.back();
                _pending.pop_back();
                _leaned = None;
                _groups.push_back(Group{_pending.size(), ++_number, None, _log.size()});
                _pairs_met.set(_pairs_met.find(next.x, next.y, next.type), _word(K_while, _number));
                _log.push_back(LogEntry{next.x, next.y, next.type});
                const bool barrier = views.open->object();   // as same()'s
                same = equal(next.x, next.y, next.ops, views.root);
                if (barrier) {
                    views.open->close(1);
                }
            }
            for (size_t k = 1; k < _groups.size() && !_turn; ++k) {
                const LogEntry& e = _log[_groups[k].from];
                _pairs_met.set(_pairs_met.find(e.x, e.y, e.type), _word(K_unequal, 0));   // the failed pair is a part of each
            }
            _forget();
            return false;
        }

        void GraphEqual::_kept_entries_of(const void* p, const ValueOps* ops) {
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                _entries.push_back(GraphKey{_keys.size(), key.size(), k.at});
                _keys.append(key);
            };
            graph_keep(views, p, ops, _cur, true, keep);
        }

        void GraphEqual::_kept_elements_of(const void* p, const ValueOps* ops) {
            auto keep = [&](const GraphKeptPart& k, std::string_view) {
                _elems.push_back(k.at);
            };
            graph_keep(views, p, ops, _cur, false, keep);
        }

        SGCL_NOINLINE auto GraphEqual::_kept(const void* a, const void* b, const ValueOps* ops) -> Call {
            // past the thread's stack: both values' elements kept (a pointer
            // element by its object, held; an element by value by its place,
            // the stated limit), compared in a frame
            if (ops->kind == ValueKind::map) {
                // by the keys' texts, both in order of them
                const size_t me = _entries.size(), mk = _keys.size();
                Frame& f = _push(K_map, a, b, ops);
                f.m_entries = me;
                f.m_keys = mk;
                _kept_entries_of(a, ops);
                const size_t na = _entries.size() - me;
                _kept_entries_of(b, ops);
                f.n = na;
                if (_entries.size() - me - na != na) {
                    _drop(f);
                    _frames.pop();
                    return Call::no;
                }
                return Call::pushed;
            }
            const size_t me = _elems.size();
            _kept_elements_of(a, ops);
            const size_t na = _elems.size() - me;
            _kept_elements_of(b, ops);
            if (_elems.size() - me - na != na) {
                _elems.resize(me);
                return Call::no;
            }
            const ValueOps* in = graph_part_ops(ops->inner());
            if (ops->kind != ValueKind::set) {
                // a list's elements side by side, in order
                const size_t m = _pairs.size();
                for (size_t i = 0; i < na; ++i) {
                    _pairs.push_back(GraphPair{_elems[me + i], _elems[me + na + i], in, _cur});
                }
                _elems.resize(me);
                Frame& f = _push(K_pairs, a, b, ops);
                f.m_pairs = m;
                f.n = na;
                return Call::pushed;
            }
            Frame& f = _push(K_set, a, b, ops);
            f.m_elems = me;
            f.n = na;
            if (!f.set) {
                f.set = std::make_unique<SetMatch>();
            }
            *f.set = _set_begin(me + na, in, a, b, ops);
            return Call::pushed;
        }

        auto GraphEqual::_set_step(Frame& f, bool have, bool r) -> Call {
            SetMatch& m = *f.set;
            for (;;) {
                if (have && _set_answer(m, r)) {
                    ++f.i;   // the element matched: the next one
                }
                if (_turn) [[unlikely]] {
                    return Call::no;
                }
                if (f.i == f.n) {
                    return Call::yes;
                }
                const void* x = _elems[f.m_elems + f.i];
                if (m.stage == SetMatch::none) {
                    _set_element(m, x);
                }
                if (!_set_next(m)) {
                    return Call::no;   // no element of b equal to it
                }
                _cur = f.views;
                views.open->check();
                const Call c = _begin(x, _elems[m.elems + m.j], m.in);
                if (c == Call::pushed) {
                    return c;
                }
                have = true;
                r = c == Call::yes;
            }
        }

        SGCL_NOINLINE void GraphEqual::_weigh() {
            // the first value's objects counted already (_masked), and the
            // second's as many as a rule: no pass over the pairs for them
            if (const size_t firsts = _firsts.firsts(); _opened <= 6 * firsts) {
                _weighed_at = std::max(6 * firsts, _opened + _opened / 4) + 1;
                return;
            }
            const size_t n = _pairs_met.objects();
            // (an element of a set of 8 is tried with 4.5 of them at the
            // worst where no other is equal: 2.25 pairs an object of either.
            // The count is some sixteenth too few, by another part each time:
            // what the last one put off is not put off by that again)
            _turn = _opened > 3 * n - 3 * n / 16;
            _weighed_at = std::max(3 * n, _opened + _opened / 4) + 1;
        }

        SGCL_NOINLINE bool GraphEqual::_masked() {
            _firsts.count();
            return _standing >= std::min(_firsts.firsts(), _firsts.seconds()) + GraphMeetings::Most || _firsts.often();
        }

        // The first value read by itself (_outgrown): as the classes' reading,
        // left where it has met as many objects as were asked for
        struct GraphReading {
            explicit GraphReading(GraphHeld& held, const char* tool)
                : hash(held)
                , nodes(tool) {}

            GraphHash hash;
            GraphClasses nodes;
            size_t next = 0;   // the node to go on with
        };

        SGCL_NOINLINE bool GraphEqual::_outgrown() {
            _read_at = _opened + _opened / 4;
            const bool barrier = views.open->object();   // as same()'s
            if (!_reading) {
                const First of = _wholes.a ? First{_wholes.a, _wholes.ops, views.root} : _value;
                _reading.reset(new GraphReading(_held, views.open->tool()));
                _reading->hash.views.inherit(views);
                (void)_reading->nodes.value(_reading->hash.nodes(of.p, of.ops, of.chain, _reading->nodes));
            }
            GraphReading& r = *_reading;
            const size_t most = _opened / PairsAnObject;
            for (; r.next < r.nodes.size() && r.nodes.objects() <= most; ++r.next) {
                _read_node(r.hash, r.next, r.nodes);
            }
            if (barrier) {
                views.open->close(1);
            }
            return r.next == r.nodes.size();
        }

        void GraphEqual::ReadingEnd::operator()(GraphReading* r) const noexcept {
            delete r;
        }

        void GraphEqual::_remember() {
            _reading.reset();
            if (!_given) {
                _given.reset(new GraphGiven);
                views.given = _given.get();
                _forget_hashes();   // (the hasher's views give it too)
                _firsts.clear();
            }
        }

        void GraphEqual::_again() {
            _turn = false;
            _unclassed = false;
            _trying = 0;
            _refuted = false;
            _leaned = None;
            _forget();
            _groups.clear();
            _opened = _matched = _failed = _standing = 0;
            _childless = LogEntry{};
            _weighed_at = FirstWeighed;
            _read_at = FirstRead;
        }

        SGCL_NOINLINE bool GraphEqual::_by_classes(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain) {
            _again();
            // what is known of pairs goes: those put off stand as equal there
            // and are not compared, those of classes are not asked again
            _pairs_met.clear();
            if (std::exchange(_anew, false)) {
                _remember();
                const bool r = _compared(a, b, ops, chain);
                if (!_turn) {
                    return r;
                }
                _again();
                _pairs_met.clear();
            }
            if (_wholes.a && !_classes) {
                (void)_classify(_wholes.a, _wholes.b, _wholes.ops, views.root, false);
                const bool r = _compared(a, b, ops, chain);
                if (!_turn) {
                    return r;
                }
                _again();
            }
            const bool lasting = std::exchange(_lasting, true);   // many comparisons from here
            auto whole = std::move(_classes);
            bool r = _classify(a, b, ops, chain, true);
            if (r) {
                r = _compared(a, b, ops, chain);
                if (_turn) [[unlikely]] {
                    _changed();
                }
            }
            if (whole) {
                _classes = std::move(whole);
                _forget_hashes();
            }
            _lasting = lasting;
            return r;
        }

        uint32_t GraphEqual::_read_nodes(GraphHash& hash, const void* p, const ValueOps* ops, const ViewLink* chain, GraphClasses& into) {
            size_t i = into.size();
            const uint32_t value = into.value(hash.nodes(p, ops, chain, into));
            for (; i < into.size(); ++i) {   // (grows while it is read)
                _read_node(hash, i, into);
            }
            return value;
        }

        void GraphEqual::_read_node(GraphHash& hash, size_t i, GraphClasses& into) {
            const GraphClasses::Node n = into.node(uint32_t(i));
            if (!n.object) {
                return;
            }
            const bool barrier = views.open->object();   // as same()'s
            const size_t h = hash.nodes(n.object, into.ops(n), views.root, into);
            into.object(uint32_t(i), h);
            if (barrier) {
                views.open->close(1);
            }
        }

        bool GraphEqual::_classify(const void* a, const void* b, const ValueOps* ops, const ViewLink* chain, bool answer) {
            _forget_hashes();   // what is known is the objects' shapes
            _remember();
            _classes.reset(new GraphClasses(views.open->tool()));
            uint32_t x, y;
            {
                GraphHash hash(_held);
                hash.views.inherit(views);
                x = _read_nodes(hash, a, ops, chain, *_classes);
                _classes->second();
                y = _read_nodes(hash, b, ops, chain, *_classes);
            }
            _classes->begin();
            bool same = true;
            for (;;) {
                same = !answer || _classes->of(x) == _classes->of(y);
                if (!same || !_checked()) {
                    break;
                }
                _forget_hashes();   // what is known is by the classes as they were
                _pairs_met.clear();
            }
            if (GraphOpen::counting.load(std::memory_order_relaxed)) [[unlikely]] {
                parted.fetch_add(_classes->steps, std::memory_order_relaxed);
            }
            _classes->settle();
            return same;
        }

        bool GraphEqual::_checked() {
            const std::vector<uint32_t> asked = _classes->asked();
            std::vector<uint32_t> ones;   // of the class under way: one object of each kind
            std::vector<GraphClasses::Kind> kinds;
            for (size_t i = 0, end; i < asked.size(); i = end) {
                const uint32_t c = _classes->of(asked[i]);
                for (end = i + 1; end < asked.size() && _classes->of(asked[end]) == c; ++end) {
                }
                // an object of the second value's for the others to be
                // compared with, so that the elements of the first one's sets
                // are read inside their own iteration, as ever
                uint32_t one = _classes->compared(c);
                for (size_t k = i; one == GraphClasses::None; ++k) {
                    if (_classes->node(asked[k]).second) {
                        one = asked[k];
                    }
                }
                ones.assign(1, one);
                for (size_t k = i; k < end; ++k) {
                    size_t kind = 0;
                    while (kind < ones.size() && asked[k] != ones[kind] && !_of_one_kind(asked[k], ones[kind])) {
                        ++kind;
                    }
                    if (kind == ones.size()) {
                        ones.push_back(asked[k]);
                    }
                    if (kind) {
                        kinds.push_back(GraphClasses::Kind{asked[k], uint32_t(kind)});
                    }
                }
            }
            _classes->part(kinds);
            return !kinds.empty();
        }

        bool GraphEqual::_of_one_kind(uint32_t x, uint32_t y) {
            if (_classes->first(y) && !_classes->first(x)) {
                std::swap(x, y);
            }
            const GraphClasses::Node& a = _classes->node(x);
            const GraphClasses::Node& b = _classes->node(y);
            const bool barrier = views.open->object();   // as same()'s
            const bool same = _compared(a.object, b.object, _classes->ops(a), views.root);
            if (barrier) {
                views.open->close(1);
            }
            if (_turn) [[unlikely]] {
                _changed();
            }
            return same;
        }

        void GraphEqual::_changed() const {
            throw std::logic_error(std::string(views.open->tool()) + ": the values were changed by the program's code while they were compared");
        }

        void GivenEnd::operator()(GraphGiven* g) const noexcept {
            delete g;
        }

        void GraphEqual::ClassesEnd::operator()(GraphClasses* c) const noexcept {
            delete c;
        }

        void graph_quote(std::string& out, std::string_view s) {
            static constexpr char Hex[] = "0123456789abcdef";
            out += '"';
            for (char c : s) {
                switch (c) {
                    case '"': out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\n': out += "\\n"; break;
                    case '\t': out += "\\t"; break;
                    case '\r': out += "\\r"; break;
                    default:
                        if (uint8_t(c) < 0x20) {
                            out += "\\u00";
                            out += Hex[uint8_t(c) >> 4];
                            out += Hex[uint8_t(c) & 15];
                        } else {
                            out += c;
                        }
                }
            }
            out += '"';
        }

        auto GraphText::text(const void* p, const ValueOps* ops) -> std::string {
            _count.views.inherit(views);
            std::string out;
            _marked(out, p, ops, GraphNames{}, views.root);
            return out;
        }

        auto GraphText::part(const void* p, const ValueOps* ops, const std::string_view* names, size_t count, const GraphViews& gv, const ViewLink* chain,
                             GraphWritten& written, const vector<field_change>& changes, std::unique_ptr<GraphGiven, GivenEnd>& given) -> std::string {
            GraphText t;
            std::string out;
            const GraphNames n{names, 0, count};
            t.views.inherit(gv);
            t.views.given = given.get();   // what the texts were given, not the outer walk
            if (!graph_is_object_part(ops) && graph_leaf(ops) && !graph_form_inside(chain, ops)) [[likely]] {
                // a number, a text: no object in it
                t._cur = chain;   // the outer walk's links: kept by it while this one writes
                t._write(out, p, ops, n);
            } else {
                // the holds of the outer walk, to the call's end: the
                // objects written are known by their addresses
                t.views.held = gv.held;
                t._count.views.inherit(t.views);
                t._count.views.held = gv.held;
                t._count.written = t._written = &written;
                t._changes = &changes;
                written.begin(changes.size());
                t._marked(out, p, ops, n, chain);
                written.end(out.size());
                if (!given && t.views.gave) [[unlikely]] {
                    given.reset(new GraphGiven);   // from the next text on, a getter is asked once at a place
                }
            }
            t.views.open->check();   // the outer walk reads on: its open values read again if the text ran the program's code
            return out;
        }

        void GraphText::_marked(std::string& out, const void* p, const ValueOps* ops, GraphNames names, const ViewLink* chain) {
            _count.walk_part(p, ops, chain);
            views.open->check();   // the value's place: under the open values of the walk it lies in
            if (_written && !_written->admit()) [[unlikely]] {
                _count.counts = GraphCounts();
                _count.walk_part(p, ops, chain);
                views.open->check();
            }
            _by_places = graph_walks_by_places;
            _cur = chain;
            if (!graph_is_object_part(ops) && ops->kind != ValueKind::pointer && _count.shared(p, ops)) {
                (void)_mark(out, p, views.types->of(ops));   // a pointer inside the value leads back to it
            }
            _write(out, p, ops, names);
        }

        void GraphText::_write(std::string& out, const void* p, const ValueOps* ops, GraphNames names) {
            const size_t bottom = _frames.size();
            if (!_begin(out, p, ops, names)) {
                return;
            }
            for (;;) {
                Frame& fr = _frames.top();
                if (_step(out, fr)) {
                    continue;
                }
                if (fr.close) {
                    out += fr.close;
                }
                if (fr.kind == K_object) [[unlikely]] {
                    const size_t n = out.size() - fr.m_items;
                    _written->wrote(fr.p, views.types->of(fr.ops), n - _nested, _again);
                    _nested = fr.m_names + n;
                    _again = fr.comma;
                }
                views.open->close(fr.opened + (fr.elem ? 1 : 0));
                _drop(fr);
                _frames.pop();
                if (_frames.size() == bottom) {
                    return;
                }
            }
        }

        auto GraphText::_push(Kind kind, char close, const void* p, const ValueOps* ops, GraphNames names) -> Frame& {
            Frame& fr = _frames.push();
            fr.kind = kind;
            fr.close = close;
            fr.comma = false;
            fr.p = p;
            fr.ops = ops;
            fr.names = names;
            fr.opened = 0;
            fr.elem = false;
            fr.i = 0;
            fr.n = 0;
            fr.m_items = _items.size();
            fr.m_names = _names.size();
            fr.views = _cur;
            return fr;
        }

        bool GraphText::_begin(std::string& out, const void* p, const ValueOps* ops, GraphNames names) {
            uint8_t opened = 0;
            const bool pushed = _chain(out, p, ops, names, opened);
            if (opened) [[unlikely]] {
                if (pushed) {
                    _frames.top().opened += opened;   // the frame of what they hold closes them
                } else {
                    views.open->close(opened);
                }
            }
            return pushed;
        }

        bool GraphText::_chain(std::string& out, const void* p, const ValueOps* ops, GraphNames names, uint8_t& opened) {
            GraphOpen& open = *views.open;
            if (graph_is_object_part(ops)) [[unlikely]] {
                // a pointer element kept past the stack: its object, held
                ops = graph_untagged(ops);
                if (!p) {
                    out += "null";
                    return false;
                }
                if (_pointer(out, nullptr, p, ops)) {
                    return false;
                }
                if (_written) [[unlikely]] {
                    _object(out, p, ops->inner(), names);
                    return true;
                }
                ops = ops->inner();
                _cur = views.root;   // an object: under the call's view alone
                opened += open.object() ? 1 : 0;   // held: the open values below not read again inside
            }
            for (;;) {
                if (_cur && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) [[unlikely]] {
                    // a view's value form: the value it gives, written plainly for its type
                    if (const MapperTable* t = find_view(_cur, ops); t && writes_value_form(*t)) {
                        const ValueOps* o = nullptr;
                        const ViewLink* below = _cur;
                        p = graph_value_form(views, *t, p, ops, o, below);
                        ops = o;
                        _cur = below;
                        names = GraphNames{};
                        continue;
                    }
                }
                if (graph_leaf(ops)) {
                    if (graph_runs_program(ops)) [[unlikely]] {
                        open.ran();
                    }
                    _scalar(out, p, ops, _resolve(names));   // out of line: the walk's own work small
                    return false;
                }
                switch (ops->kind) {
                    case ValueKind::optional: {
                        if (!ops->has_value(p)) {
                            out += "null";
                            return false;
                        }
                        const void* v = ops->value(p);
                        if (graph_reread(ops->inner())) {
                            open.optional(p, ops, v);   // open while what it holds is written (DESIGN 1514)
                            ++opened;
                        }
                        p = v;
                        ops = ops->inner();
                        continue;
                    }
                    case ValueKind::pointer: {
                        if (!ops->has_value(p)) {
                            out += "null";
                            return false;
                        }
                        const void* v = ops->value(p);
                        if (_pointer(out, p, v, ops)) {
                            return false;
                        }
                        if (_written) [[unlikely]] {
                            _object(out, v, ops->inner(), names);
                            return true;
                        }
                        p = v;
                        ops = ops->inner();
                        _cur = views.root;   // an object: under the call's view alone
                        opened += open.object() ? 1 : 0;   // held: the open values below not read again inside
                        continue;
                    }
                    case ValueKind::record:
                        return _record(out, p, ops);
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set:
                        return _list(out, p, ops, names);
                    case ValueKind::tuple: {
                        out += '(';
                        Frame& fr = _push(K_tuple, ')', p, ops, GraphNames{});
                        fr.n = _gather(p, ops);
                        return true;
                    }
                    case ValueKind::map:
                        if (ops->is_empty(p)) {
                            out += "{}";
                            return false;
                        }
                        if (!graph_by_calls(_by_places) || views.apart(p, ops, _cur)) {
                            out += '{';
                            return _kept(out, p, ops, names);
                        }
                        _map(out, p, ops, names);
                        return false;
                    case ValueKind::variant: {
                        const ValueOps* a = nullptr;
                        const void* v = ops->alternative(p, &a);
                        const size_t i = ops->index(p);
                        if (i < names.count) {
                            out += _resolve(names)[i];
                        } else {
                            out += "<" + std::to_string(i) + ">";
                        }
                        out += '(';
                        if (!v) {
                            out += ')';
                            return false;
                        }
                        if (graph_reread(a)) {
                            open.variant(p, ops, i, v);   // open while its alternative is written
                            ++opened;
                        }
                        _push(K_one, ')', v, a, GraphNames{}).n = 1;
                        return true;
                    }
                    default:
                        return false;
                }
            }
        }

        void GraphText::_flat_fields(std::string& out, const MapperTable& fs, const void* p, size_t n) {
            GraphOpen& open = *views.open;
            const ViewLink* here = _cur;
            for (size_t i = 0; i < n; ++i) {
                const MapperEntry& fi = fs[i];
                _cur = here;
                open.check();   // every field: the record under the open values (DESIGN 1514)
                if (i) {
                    out += ", ";
                }
                out.append(fi.name);
                out += ": ";
                if (!fi.names_count && graph_leaf(fi.ops) && !_viewed(fi.ops)) {
                    if (graph_runs_program(fi.ops)) [[unlikely]] {
                        open.ran();
                    }
                    _scalar(out, fi.at(p), fi.ops, Names{nullptr, nullptr, 0});
                    continue;
                }
                const size_t at = _names.size();
                graph_name_ptrs_of(fs, fi, _names);
                _begin(out, fi.at(p), fi.ops, GraphNames{nullptr, at, fi.names_count});
                _names.resize(at);
            }
        }

        SGCL_NOINLINE bool GraphText::_record(std::string& out, const void* p, const ValueOps* ops) {
            GraphOpen& open = *views.open;
            field_list list;
            const MapperTable* t = graph_record_table(views, p, ops, _cur, list);
            if (!t) {
                out += ops->type;   // no view: the type's name, as a text place writes a record
                return false;
            }
            open.check();
            out += '{';
            const MapperTable& fs = *t;
            const ViewLink* here = _cur;
            const size_t n = fs.size();
            size_t i = 0;
            while (i < n && !(fs[i].flags & (NoGet | GetsThrough | Viewed)) && _flat(fs[i].at(p), fs[i].ops)) {
                ++i;   // no call of the program's code here: is_empty, a kind
            }
            _flat_fields(out, fs, p, i);
            if (i == n) {
                out += '}';
                return false;
            }
            _cur = here;
            Frame& fr = _push(K_record, '}', p, ops, GraphNames{});
            fr.comma = i > 0;
            for (; i < n; ++i) {
                const MapperEntry& fi = fs[i];
                if (fi.flags & NoGet) [[unlikely]] {
                    continue;   // a mapper's write-only entry: no value
                }
                const size_t at = _names.size();
                graph_name_ptrs_of(fs, fi, _names);
                const ValueOps* o = nullptr;
                open.check();   // every field: the record under the open values
                const void* v = graph_entry(views, fs, fi, p, o);
                _items.push_back(GraphItem{v, nullptr, o, fi.name.data(), fi.name.size(), 0, 0, at, fi.names_count, 0, graph_below(views, here, fs, fi)});
            }
            fr.n = _items.size() - fr.m_items;
            if (!fr.n) {
                _frames.pop();
                out += '}';
                return false;
            }
            return true;
        }

        size_t GraphText::_gather(const void* p, const ValueOps* ops) {
            const size_t from = _items.size();
            graph_parts(views, p, ops, _cur, [&](const GraphPart& part) {
                _items.push_back(GraphItem{part.value, nullptr, part.ops, nullptr, 0, 0, 0, 0, 0, part.index, part.views});
                return true;
            });
            return _items.size() - from;
        }

        SGCL_NOINLINE bool GraphText::_list(std::string& out, const void* p, const ValueOps* ops, GraphNames names) {
            const bool viewed = _viewed(ops->inner());
            if (ops->bytes && !viewed) {
                static constexpr char Hex[] = "0123456789abcdef";
                out += "h'";
                // bytes: the callback runs none of the program's code
                graph_for_each_plain(*views.open, p, ops, &out, [](void* c, const void* e) {
                    auto& o = *static_cast<std::string*>(c);
                    const uint8_t b = uint8_t(*static_cast<const std::byte*>(e));
                    o += Hex[b >> 4];
                    o += Hex[b & 15];
                    return true;
                });
                out += '\'';
                return false;
            }
            out += '[';
            const ValueOps* in = ops->inner();
            if (graph_leaf(in) && !viewed) {
                struct Ctx {
                    std::string* out;
                    const ValueOps* in;
                    Names names;
                    bool first;
                } ctx{&out, in, _resolve(names), true};
                if (graph_runs_program(in) && graph_indexed(ops)) [[unlikely]] {
                    // a type's own text runs the program's code, which may
                    // shrink the sequence or move what holds it: the open
                    // values and the count read again at each element
                    GraphOpen& open = *views.open;
                    for (size_t i = 0; i < ops->count(p); ++i) {
                        if (i) {
                            out += ", ";
                        }
                        const ValueOps* e = nullptr;
                        _scalar(out, ops->element_of(p, i, &e), e, ctx.names);
                        open.ran();
                        open.check();
                    }
                    out += ']';
                    return false;
                }
                // a list's or a set's: a type's own text read again before
                // the iteration goes on
                struct Each {
                    Ctx* ctx;
                    GraphOpen* open;
                } each{&ctx, graph_runs_program(in) ? views.open : nullptr};
                // a type's own text: core's checked walk (a node container's
                // nodes held, the test after each element); the library's
                // scalars run none of the program's code: core's walk
                graph_for_each(*views.open, p, ops, &each, [](void* c, const void* e) {
                    auto* w = static_cast<Each*>(c);
                    Ctx* x = w->ctx;
                    if (!x->first) {
                        *x->out += ", ";
                    }
                    x->first = false;
                    _scalar(*x->out, e, x->in, x->names);
                    if (w->open) [[unlikely]] {
                        w->open->ran();
                        w->open->check();
                    }
                    return true;
                }, graph_runs_program(in) ? GraphWalk::checked : GraphWalk::core);
                out += ']';
                return false;
            }
            if (graph_indexed(ops)) {
                const size_t n = ops->kind == ValueKind::fixed ? ops->fixed_count : ops->count(p);
                if (n == 0) {
                    out += ']';
                    return false;
                }
                Frame& fr = _push(K_list, ']', p, ops, names);
                fr.n = n;
                return true;
            }
            if (!graph_by_calls(_by_places) || views.apart(p, ops, _cur)) {
                return _kept(out, p, ops, names);
            }
            // a list's, a set's elements by core's checked walk, each by a call
            struct Ctx {
                GraphText* t;
                std::string* out;
                const ValueOps* in;
                const ViewLink* here;
                GraphNames names;
                bool first;
            } ctx{this, &out, in, _cur, names, true};
            // core's checked walk: a node container's nodes held, an element
            // the program's code erased meanwhile passed over, the open
            // values' test after each (package 1560); where graph_walk_code finds no read of them runs any, core's walk
            graph_for_each(*views.open, p, ops, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                if (!x->first) {
                    *x->out += ", ";
                }
                x->first = false;
                x->t->_cur = x->here;
                x->t->_write(*x->out, e, x->in, x->names);
                x->t->views.open->check();   // back into the iteration: the container under the open values
                return true;
            }, graph_walk_code(views, p, ops, _cur, false));
            _cur = ctx.here;
            out += ']';
            return false;
        }

        SGCL_NOINLINE void GraphText::_map(std::string& out, const void* p, const ValueOps* ops, GraphNames names) {
            out += '{';
            struct Ctx {
                GraphText* t;
                std::string* out;
                const ValueOps* in;
                const ViewLink* here;
                GraphNames names;
                bool first;
            } ctx{this, &out, ops->inner(), _cur, names, true};
            graph_for_each_entry(*views.open, p, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                auto* x = static_cast<Ctx*>(c);
                x->t->views.open->check();
                if (!x->first) {
                    *x->out += ", ";
                }
                x->first = false;
                graph_quote(*x->out, key);
                *x->out += ": ";
                x->t->_cur = x->here;
                x->t->_write(*x->out, v, x->in, x->names);
                x->t->views.open->check();   // back into the iteration: the map under the open values
                return true;
            }, true, graph_walk_code(views, p, ops, _cur, false));
            _cur = ctx.here;
            out += '}';
        }

        bool GraphText::_pointer(std::string& out, const void* p, const void* v, const ValueOps* ops) {
            const uint32_t type = views.types->of(ops->inner());
            if (_written && _written->references && _reference(out, v, type)) [[unlikely]] {
                return true;
            }
            const uint32_t reached = _count.counts.get(v, type);
            if (reached > 1 && _mark(out, v, type)) {
                return true;   // written before: #n#
            }
            if (!reached && p) {
                views.hold(p, ops);   // one the count never met (the program's code put it in place since): held by the walk
            }
            return false;
        }

        SGCL_NOINLINE bool GraphText::_reference(std::string& out, const void* v, uint32_t type) {
            const size_t change = _written->change_of(v, type);
            if (change == GraphWritten::None) {
                return false;
            }
            // the change by its path, or by its place among the changes
            // where the path is long, or begins at an earlier change itself
            // (GraphPath): a reference's length is bounded
            const string& path = (*_changes)[change].path;
            out += "#(";
            if (path.size() <= LongestPath && !path.as_string_view().starts_with('#')) {
                out += path.as_string_view();
            } else {
                out += "change " + std::to_string(change);
            }
            out += ")#";
            return true;
        }

        SGCL_NOINLINE void GraphText::_object(std::string& out, const void* v, const ValueOps* in, GraphNames names) {
            Frame& fr = _push(K_object, 0, v, in, names);
            fr.m_items = out.size();
            fr.m_names = _nested;
            _nested = 0;
            fr.comma = _again;
            _again |= _written->change_of(v, views.types->of(in)) != GraphWritten::None;
            fr.views = views.root;   // an object: under the call's view alone
            fr.n = 1;
            fr.opened = views.open->object() ? 1 : 0;   // held: the open values below not read again inside
        }

        SGCL_NOINLINE bool GraphText::_kept(std::string& out, const void* p, const ValueOps* ops, GraphNames names) {
            // past the thread's stack: the elements kept (a pointer element
            // by its object, held; an element by value by its place, the
            // stated limit), written from a frame; a map's in order of its
            // keys' texts (core's sorted iteration runs none of the
            // program's code here: only the elements are kept)
            const bool map = ops->kind == ValueKind::map;
            const size_t mk = _keys.size();
            Frame& fr = _push(map ? K_kept_map : K_kept, map ? '}' : ']', p, ops, names);
            fr.m_names = mk;
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                _items.push_back(GraphItem{k.at, nullptr, k.ops, nullptr, 0, _keys.size(), key.size(), 0, 0, 0, fr.views});
                _keys.append(key);
            };
            graph_keep(views, p, ops, _cur, true, keep);
            fr.n = _items.size() - fr.m_items;
            if (!fr.n) {
                _keys.resize(mk);
                _frames.pop();
                out += map ? '}' : ']';
                return false;
            }
            return true;
        }

        bool GraphText::_step(std::string& out, Frame& fr) {
            GraphOpen& open = *views.open;
            if (fr.elem) {
                open.close(1);   // the element done: nothing reads it again
                fr.elem = false;
            }
            while (fr.i < fr.n) {
                const size_t i = fr.i++;
                open.check();   // the part's place: under the open values (DESIGN 1514)
                switch (fr.kind) {
                    case K_record: {
                        const GraphItem& it = _items[fr.m_items + i];   // read before _begin, which may add items
                        if (i || fr.comma) {
                            out += ", ";
                        }
                        out.append(it.name, it.name_len);
                        out += ": ";
                        _cur = it.views;
                        if (_begin(out, it.a, it.ops, GraphNames{nullptr, it.names, it.names_count})) {
                            return true;
                        }
                        break;
                    }
                    case K_list: {
                        if (fr.ops->kind != ValueKind::fixed && i >= fr.ops->count(fr.p)) [[unlikely]] {
                            fr.i = fr.n;   // shrunk by the program's code meanwhile: written to its end
                            break;
                        }
                        if (i) {
                            out += ", ";
                        }
                        const ValueOps* eo = nullptr;
                        const void* e = fr.ops->element_of(fr.p, i, &eo);
                        _cur = fr.views;
                        if (graph_reread(eo)) {
                            // open while it is written: the program's code
                            // there may move it
                            open.element(fr.p, fr.ops, i, e, fr.ops->kind == ValueKind::fixed ? fr.ops->fixed_count : fr.ops->count(fr.p));
                            fr.elem = true;
                        }
                        if (_begin(out, e, eo, fr.names)) {
                            return true;
                        }
                        if (fr.elem) {
                            open.close(1);
                            fr.elem = false;
                        }
                        break;
                    }
                    case K_tuple: {
                        if (i) {
                            out += ", ";
                        }
                        const GraphItem it = _items[fr.m_items + i];
                        _cur = it.views;
                        if (_begin(out, it.a, it.ops, GraphNames{})) {
                            return true;
                        }
                        break;
                    }
                    case K_one:
                    case K_object:
                        _cur = fr.views;
                        if (_begin(out, fr.p, fr.ops, fr.names)) {
                            return true;
                        }
                        break;
                    case K_kept:
                    case K_kept_map: {
                        if (i) {
                            out += ", ";
                        }
                        const GraphItem it = _items[fr.m_items + i];
                        if (fr.kind == K_kept_map) {
                            graph_quote(out, std::string_view(_keys).substr(it.key, it.key_len));
                            out += ": ";
                        }
                        _cur = it.views;
                        if (_begin(out, it.a, it.ops, fr.names)) {
                            return true;
                        }
                        break;
                    }
                }
            }
            return false;
        }

        SGCL_NOINLINE bool GraphText::_mark(std::string& out, const void* v, uint32_t type) {
            bool first;
            const size_t n = size_t(_marks.word(_marks.emplace(v, nullptr, type, _marks.size() + 1, first)));
            out += "#" + std::to_string(n) + (first ? "=" : "#");
            return !first;
        }

        // An enumeration's value set_int refused: one of a 64-bit unsigned type
        // of 2^63 or more, set as the unsigned number it is. Its own type's
        // value, which set_uint takes; were it refused, the copy would differ
        // from its source silently, so the refusal ends the program
        static SGCL_NOINLINE void graph_enum_unsigned(void* dst, const void* src, const ValueOps* ops) noexcept {
            if (!ops->set_uint(dst, ops->get_uint(src))) {
                std::abort();
            }
        }

        // Whether an enumeration's value read as negative is one of an
        // unsigned 64-bit type of 2^63 or more: its type's set_int refuses -1
        // (a narrower unsigned type's get_int is never negative)
        static SGCL_NOINLINE bool graph_enum_is_unsigned(const ValueOps* ops) noexcept {
            alignas(uint64_t) unsigned char scratch[sizeof(uint64_t)] = {};
            return ops->size == sizeof(uint64_t) && !ops->set_int(scratch, -1);
        }

        SGCL_NOINLINE void GraphText::_scalar(std::string& out, const void* p, const ValueOps* ops, const Names& names) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    out += ops->get_bool(p) ? "true" : "false";
                    return;
                case ValueKind::signed_integer:
                    out += std::to_string(ops->get_int(p));
                    return;
                case ValueKind::unsigned_integer:
                    out += std::to_string(ops->get_uint(p));
                    return;
                case ValueKind::enumeration: {
                    const int64_t v = ops->get_int(p);
                    if (v >= 0 && uint64_t(v) < names.count) {
                        out += names[size_t(v)];
                    } else if (v < 0 && graph_enum_is_unsigned(ops)) [[unlikely]] {
                        out += std::to_string(ops->get_uint(p));   // the unsigned number it is (DESIGN 1565, round 4)
                    } else {
                        out += std::to_string(v);
                    }
                    return;
                }
                case ValueKind::floating: {
                    char buf[40];
                    const size_t n = ops->number_text(p, buf);
                    out.append(buf, n);
                    return;
                }
                case ValueKind::string:
                case ValueKind::text:
                    graph_quote(out, ops->get_text(p).as_string_view());
                    return;
                default:
                    out += ops->to_json(p).to_string().as_string_view();
                    return;
            }
        }

        void GraphDiff::diff(const void* a, const void* b, const ValueOps* ops) {
            _cur = views.root;
            _by_places = graph_walks_by_places;
            _a = a;
            _b = b;
            _of = ops;
            _run(a, b, ops, GraphNames{}, 0);
        }

        void GraphDiff::_run(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end) {
            const size_t bottom = _frames.size();
            if (!_begin(a, b, ops, names, end)) {
                return;
            }
            for (;;) {
                Frame& fr = _frames.top();
                if (_step(fr)) {
                    continue;
                }
                _items.resize(fr.m_items);
                _keys.resize(fr.m_keys);
                _names.resize(fr.m_names);
                views.open->close(fr.opened + (fr.elem ? 2 : 0));
                _frames.pop();
                if (_frames.size() == bottom) {
                    return;
                }
            }
        }

        auto GraphDiff::_push(Kind kind, const ValueOps* ops, GraphNames names, size_t end) -> Frame& {
            Frame& fr = _frames.push();
            fr.kind = kind;
            fr.ops = ops;
            fr.names = names;
            fr.end = end;
            fr.i = 0;
            fr.nx = 0;
            fr.m_items = _items.size();
            fr.m_keys = _keys.size();
            fr.m_names = _names.size();
            fr.opened = 0;
            fr.elem = false;
            fr.again = _keep;
            return fr;
        }

        // What diff_fields asks of the objects gone through from the first one
        // met again on (GraphDiff::_pass)
        struct GraphAgain {
            explicit GraphAgain(GraphViews& views) noexcept
                : size(views) {}

            GraphSize size;
            GraphGiven* given = nullptr;                 // what was given to what is kept (GraphDiff::_resume), the comparison's; null before any
            GraphPairTable pairs;                        // those met of two objects both gone through before, and those of one not gone through
            std::vector<const ValueOps*> types;          // by their numbers
            std::vector<std::array<size_t, 2>> sizes;    // the objects' of each pair gone through that are met first there, 0: not asked for
            size_t again = 0;                            // what the objects met again come to,
            size_t first = 0;                            // and those gone through, where counted
            bool counted = false;
            bool parted = false;                         // the objects are in classes
        };

        void GraphDiff::AgainEnd::operator()(GraphAgain* a) const noexcept {
            delete a;
        }

        size_t GraphDiff::_size(size_t side, size_t i) {
            if (_again->sizes.size() < _passed.size()) {
                _again->sizes.resize(_passed.size());
            }
            if (!_again->sizes[i][side]) {
                const GraphPassed::Pair p = _passed[i];
                if (p.type >= _again->types.size()) {
                    _again->types.resize(p.type + 1);
                }
                const ValueOps*& type = _again->types[p.type];
                if (!type) {
                    type = views.types->ops_of(p.type);
                }
                const bool keep = _keep;
                _resume(true);   // (asked at the object's own places)
                const size_t n = _again->size.of(side ? p.y : p.x, type);
                _resume(keep);
                _again->sizes[i][side] = n;
            }
            return _again->sizes[i][side];
        }

        void GraphDiff::_part() {
            _comparison().part();
            _again->parted = true;
            _resume(_keep);        // (the objects of the classes are the ones given there)
            views.open->check();   // the program's code ran
        }

        void GraphDiff::_resume_again(bool keep) {
            _keep = keep;
            if (!_again->given && ((keep && views.gave) || _again->parted)) [[unlikely]] {
                _again->given = _comparison().remember();
            }
            views.given = keep || _again->parted ? _again->given : nullptr;
        }

        SGCL_NOINLINE auto GraphDiff::_weighed(const void* pa, const void* pb, const void* x, const void* y, const ValueOps* ops, uint32_t type,
                                               const GraphPassed::Found& found) -> Pass {
            static constexpr size_t None = GraphPassed::None;
            const ValueOps* const in = ops->inner();
            const bool met_x = found.x != None, met_y = found.y != None, met = met_x || met_y;
            if ((met_x && _passed[found.x].y == y) || (met_y && _passed[found.y].x == x)) {
                return Pass::over;   // (a cycle, as a rule)
            }
            if (!_again) {
                _again.reset(new GraphAgain(views));
            }
            GraphAgain& g = *_again;
            if (met) {
                bool first;
                if (met_x && met_y) {
                    (void)g.pairs.emplace(x, y, type, 0, first);
                } else {
                    first = g.pairs.find(x, y, type) == GraphPairTable::npos;
                }
                if (!first) {
                    return Pass::over;
                }
            }
            if (pa) {
                views.hold(pa, ops);   // to the call's end: the tables know them by their addresses
                views.hold(pb, ops);
            }
            if (g.parted && _equal->alike(x, y, in)) {
                return Pass::over;
            }
            if (met) {
                const size_t pairs = _passed.size() + g.pairs.size();
                if (!g.parted && pairs >= LeastParted && pairs > 3 * _passed.objects()) {
                    _part();
                    if (_equal->alike(x, y, in)) {
                        return Pass::over;
                    }
                }
                const size_t most = graph_bounds.met_again;
                const size_t size = (met_x ? _size(0, found.x) : 0) + (met_y ? _size(1, found.y) : 0);
                if (!g.counted && g.again + size > most) {
                    if (!g.parted) {
                        _part();
                        if (_equal->alike(x, y, in)) {
                            return Pass::over;
                        }
                    }
                    for (size_t i = 0; i < _passed.size(); ++i) {   // in the order they were met: the getters' order is the values'
                        g.first += _passed[i].of_x ? _size(0, i) : 0;
                        g.first += _passed[i].of_y ? _size(1, i) : 0;
                    }
                    g.counted = true;
                }
                views.open->check();   // the program's code ran
                if (g.counted && g.again + size > g.first + most) {
                    if (!met_x || !met_y) {
                        bool first;
                        (void)g.pairs.emplace(x, y, type, 0, first);
                    }
                    return Pass::whole;
                }
                g.again += size;
                _resume(true);   // gone through again: what it holds, and all below
            }
            if (!met_x || !met_y) {
                _passed.add(x, y, type, found);
                if (g.counted) {
                    const size_t i = _passed.size() - 1;
                    g.first += (met_x ? 0 : _size(0, i)) + (met_y ? 0 : _size(1, i));
                    views.open->check();
                }
            }
            return Pass::into;
        }

        GraphEqual& GraphDiff::_comparison() {
            if (!_equal) {
                _equal.emplace();
                _equal->lasting(_a, _b, _of);
                _equal->views.inherit(views);
            }
            return *_equal;
        }

        bool GraphDiff::_begin(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end) {
            uint8_t opened = 0;
            const bool pushed = _chain(a, b, ops, names, end, opened);
            if (opened) [[unlikely]] {
                if (pushed) {
                    _frames.top().opened += opened;   // the frame of what they hold closes them
                } else {
                    views.open->close(opened);
                }
            }
            return pushed;
        }

        bool GraphDiff::_chain(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end, uint8_t& opened) {
            GraphOpen& open = *views.open;
            if (graph_is_object_part(ops)) [[unlikely]] {
                // two pointer elements kept past the stack: their objects, held
                if (!a || !b) {
                    _whole(a, b, ops, names, end);   // (the text and the equality read the kept parts too)
                    return false;
                }
                if (a == b) {
                    return false;   // the same object
                }
                const ValueOps* const pointer = graph_untagged(ops);
                if (const Pass pass = _pass(nullptr, nullptr, a, b, pointer); pass != Pass::into) [[unlikely]] {
                    if (pass == Pass::whole) {
                        _whole(a, b, ops, names, end);
                    }
                    return false;
                }
                ops = pointer->inner();
                _cur = views.root;   // two objects: under the call's view alone
                opened += open.object() ? 1 : 0;   // held: the open values below not read again inside
            }
            for (;;) {
                if (_cur && ops->kind != ValueKind::optional && ops->kind != ValueKind::pointer) [[unlikely]] {
                    // a view's value form: the values it gives, compared plainly for their type
                    if (const MapperTable* t = find_view(_cur, ops); t && writes_value_form(*t)) {
                        const ValueOps* o = nullptr;
                        const ViewLink* below = _cur;
                        const ViewLink* below_b = _cur;
                        const void* va = graph_value_form(views, *t, a, ops, o, below);
                        open.check();   // b's place: under the open values a's value form may have moved
                        b = graph_value_form(views, *t, b, ops, o, below_b);
                        a = va;
                        ops = o;
                        _cur = below;
                        names = GraphNames{};
                        continue;
                    }
                }
                switch (ops->kind) {
                    case ValueKind::record:
                        _record(a, b, ops, end);
                        return true;
                    case ValueKind::pointer: {
                        if (!ops->has_value(a) || !ops->has_value(b)) {
                            break;
                        }
                        const void* x = ops->value(a);
                        const void* y = ops->value(b);
                        if (x == y) {
                            return false;   // the same object
                        }
                        if (const Pass pass = _pass(a, b, x, y, ops); pass != Pass::into) [[unlikely]] {
                            if (pass == Pass::over) {
                                return false;
                            }
                            break;   // whole
                        }
                        a = x;
                        b = y;
                        ops = ops->inner();
                        _cur = views.root;   // two objects: under the call's view alone
                        opened += open.object() ? 1 : 0;   // held: the open values below not read again inside
                        continue;
                    }
                    case ValueKind::optional: {
                        if (!ops->has_value(a) || !ops->has_value(b)) {
                            break;
                        }
                        const void* va = ops->value(a);
                        const void* vb = ops->value(b);
                        if (graph_reread_pair(_cur, ops->inner())) {
                            // open while what they hold is compared (DESIGN 1514)
                            open.optional(a, ops, va);
                            open.optional(b, ops, vb);
                            opened += 2;
                        }
                        a = va;
                        b = vb;
                        ops = ops->inner();
                        continue;
                    }
                    case ValueKind::sequence:
                    case ValueKind::fixed: {
                        if (ops->bytes && !(_cur && graph_formed(_cur, ops))) {
                            break;
                        }
                        if (graph_indexed(ops)) {
                            Frame& fr = _push(K_indexed, ops, names, end);
                            fr.a = a;
                            fr.b = b;
                            fr.views = _cur;
                            return true;
                        }
                        if (!graph_by_calls(_by_places) || views.placeless(a, b, ops, _cur)) {
                            _kept(a, b, ops, names, end);
                            return true;
                        }
                        _list(a, b, ops, names, end);
                        return false;
                    }
                    case ValueKind::map:
                        if (!graph_by_calls(_by_places) || views.placeless(a, b, ops, _cur)) {
                            _kept(a, b, ops, names, end);
                            return true;
                        }
                        _map(a, b, ops, names, end);
                        return false;
                    case ValueKind::variant: {
                        const size_t index = ops->index(a);
                        if (index == ops->index(b)) {
                            const ValueOps* x = nullptr;
                            const ValueOps* y = nullptr;
                            const void* va = ops->alternative(a, &x);
                            const void* vb = ops->alternative(b, &y);
                            if (!va) {
                                return false;   // both valueless: no change
                            }
                            if (graph_reread_pair(_cur, x)) {
                                open.variant(a, ops, index, va);
                                open.variant(b, ops, index, vb);
                                opened += 2;
                            }
                            a = va;
                            b = vb;
                            ops = x;
                            names = GraphNames{};
                            continue;
                        }
                        break;
                    }
                    default:
                        break;
                }
                _whole(a, b, ops, names, end);
                return false;
            }
        }

        SGCL_NOINLINE void GraphDiff::_record(const void* a, const void* b, const ValueOps* ops, size_t end) {
            Frame& fr = _push(K_record, ops, GraphNames{}, end);
            GraphOpen& open = *views.open;
            field_list fa, fb;
            const MapperTable& x = graph_table(views, a, ops, _cur, fa);
            open.check();   // b's place: under the open values a's describe may have moved
            const MapperTable& y = graph_table(views, b, ops, _cur, fb);
            for (size_t i = 0; i < x.size() && i < y.size(); ++i) {
                if (x[i].flags & NoGet) [[unlikely]] {
                    continue;   // a mapper's write-only entry: no value
                }
                const size_t at = _names.size();
                graph_names_of(x, x[i], _names);
                const ValueOps* ox = nullptr;
                const ValueOps* oy = nullptr;
                open.check();   // every field: both records under the open values (DESIGN 1514)
                const void* va = graph_entry(views, x, x[i], a, ox);
                open.check();
                const void* vb = graph_entry(views, y, y[i], b, oy);
                _items.push_back(GraphItem{va, vb, ox, x[i].name.data(), x[i].name.size(), 0, 0, at, x[i].names_count, 0, graph_below(views, _cur, x, x[i])});
            }
            fr.nx = _items.size() - fr.m_items;
        }

        SGCL_NOINLINE void GraphDiff::_kept(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end) {
            const bool map = ops->kind == ValueKind::map;
            Frame& fr = _push(map ? K_kept_map : K_kept_list, ops, names, end);
            fr.views = _cur;
            fr.j = 0;
            if (map) {
                // both in order of their keys' texts: a's entries, then b's
                auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                    _items.push_back(GraphItem{k.at, nullptr, k.ops, nullptr, 0, _keys.size(), key.size(), 0, 0, 0, nullptr});
                    _keys.append(key);
                };
                graph_keep(views, a, ops, _cur, true, keep);
                fr.nx = _items.size() - fr.m_items;
                graph_keep(views, b, ops, _cur, true, keep);
                fr.ny = _items.size() - fr.m_items - fr.nx;
                return;
            }
            // a's elements in the items' a, b's in their b, by index
            size_t i = 0;
            auto keep_a = [&](const GraphKeptPart& k, std::string_view) {
                _items.push_back(GraphItem{k.at, nullptr, k.ops, nullptr, 0, 0, 0, 0, 0, 0, nullptr});
            };
            graph_keep(views, a, ops, _cur, false, keep_a);
            fr.nx = _items.size() - fr.m_items;
            auto keep_b = [&](const GraphKeptPart& k, std::string_view) {
                if (i < fr.nx) {
                    _items[fr.m_items + i].b = k.at;
                } else {
                    _items.push_back(GraphItem{nullptr, k.at, k.ops, nullptr, 0, 0, 0, 0, 0, 0, nullptr});
                }
                ++i;
            };
            graph_keep(views, b, ops, _cur, false, keep_b);
            fr.ny = i;
        }

        SGCL_NOINLINE void GraphDiff::_list(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end) {
            // b's elements kept (a pointer element by its object, held; one
            // by value by its place: the stated limit); a's inside its own
            // iteration, each compared with b's of its index by a call
            const size_t mi = _items.size();
            auto keep = [&](const GraphKeptPart& k, std::string_view) {
                _items.push_back(GraphItem{k.at, nullptr, k.ops, nullptr, 0, 0, 0, 0, 0, 0, nullptr});
            };
            graph_keep(views, b, ops, _cur, false, keep);
            struct Ctx {
                GraphDiff* d;
                const ValueOps* in;
                const ViewLink* here;
                GraphNames names;
                size_t end, mi, ny, i;
                bool keep;
            } ctx{this, ops->inner(), _cur, names, end, mi, _items.size() - mi, 0, _keep};
            // a's by core's checked walk: a node container's nodes held, an
            // element the program's code erased meanwhile passed over, the
            // open values' test after each (package 1560); where graph_walk_code finds no read of them runs any, core's
            // walk
            graph_for_each(*views.open, a, ops, &ctx, [](void* c, const void* e) {
                auto* x = static_cast<Ctx*>(c);
                GraphDiff& d = *x->d;
                const size_t i = x->i++;
                const size_t at = d._path.at(x->end, i);
                d._resume(x->keep);
                const GraphKeptPart k = graph_kept(d.views, e, x->in);
                if (i >= x->ny) {
                    d._change(at, d._text(0, k.at, k.ops, x->here, x->names), "(none)");
                } else {
                    d._cur = x->here;
                    d._run(k.at, d._items[x->mi + i].a, k.ops, x->names, at);
                }
                d.views.open->check();   // back into the iteration: the list under the open values
                return true;
            }, graph_walk_code(views, a, ops, _cur, false));
            _resume(ctx.keep);
            const ValueOps* in = graph_part_ops(ctx.in);
            for (size_t i = ctx.i; i < ctx.ny; ++i) {
                const size_t at = _path.at(end, i);
                _change(at, "(none)", _text(1, _items[mi + i].a, in, ctx.here, names));
            }
            _items.resize(mi);
            _cur = ctx.here;
        }

        SGCL_NOINLINE void GraphDiff::_map(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end) {
            // b's entries in order of their keys' texts, kept (a value by
            // value by its place: the stated limit), or core's copies of them
            // where they have no place
            const size_t mi = _items.size(), mk = _keys.size();
            MapWalk w{this, a, ops, _cur, names, end, mi, 0, 0, _keep};
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                _items.push_back(GraphItem{k.at, nullptr, k.ops, nullptr, 0, _keys.size(), key.size(), 0, 0, 0, nullptr});
                _keys.append(key);
            };
            if (graph_entries_copied(*views.open, b, ops)) [[unlikely]] {
                graph_with_entries(*views.open, b, ops, &w, [](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<MapWalk*>(c);
                    GraphDiff& d = *x->d;
                    d._items.push_back(GraphItem{v, nullptr, x->ops->inner(), nullptr, 0, d._keys.size(), key.size(), 0, 0, 0, nullptr});
                    d._keys.append(key);
                    return true;
                }, [](void* c) {
                    auto* x = static_cast<MapWalk*>(c);
                    x->d->_map_entries(*x);
                });
            } else {
                graph_keep(views, b, ops, _cur, true, keep);
                _map_entries(w);
            }
            _items.resize(mi);
            _keys.resize(mk);
            _cur = w.here;
        }

        void GraphDiff::_map_entries(MapWalk& w) {
            w.ny = _items.size() - w.mi;
            // a's in the same order, by core's checked walk (core's key order
            // where graph_walk_code finds no read runs code): b's before it
            // are b's alone, one of its key's text the pair compared
            graph_for_each_entry(*views.open, w.a, w.ops, &w, [](void* c, std::string_view kx, const void* v) {
                auto* x = static_cast<MapWalk*>(c);
                GraphDiff& d = *x->d;
                d.views.open->check();
                d._resume(x->keep);
                while (x->j < x->ny && d._map_key(*x) < kx) {
                    d._map_added(*x);
                }
                const size_t at = d._path.at(x->end, kx);
                const GraphKeptPart k = graph_kept(d.views, v, x->ops->inner());
                if (x->j < x->ny && d._map_key(*x) == kx) {
                    const void* y = d._items[x->mi + x->j++].a;
                    d._cur = x->here;
                    d._run(k.at, y, k.ops, x->names, at);
                } else {
                    d._change(at, d._text(0, k.at, k.ops, x->here, x->names), "(none)");
                }
                d.views.open->check();   // back into the iteration: the map under the open values
                return true;
            }, true, graph_walk_code(views, w.a, w.ops, w.here, false));
            _resume(w.keep);
            while (w.j < w.ny) {
                _map_added(w);
            }
        }

        std::string_view GraphDiff::_map_key(const MapWalk& w) const {
            const GraphItem& it = _items[w.mi + w.j];
            return std::string_view(_keys).substr(it.key, it.key_len);
        }

        void GraphDiff::_map_added(MapWalk& w) {
            const size_t at = _path.at(w.end, _map_key(w));
            _change(at, "(none)", _text(1, _items[w.mi + w.j].a, graph_part_ops(w.ops->inner()), w.here, w.names));
            ++w.j;
        }

        SGCL_NOINLINE void GraphDiff::_whole(const void* a, const void* b, const ValueOps* ops, GraphNames names, size_t end) {
            bool same;
            if (!graph_is_object_part(ops) && graph_leaf(ops)) {
                same = graph_runs_program(ops) ? GraphEqual::program_equal(a, b, ops, *views.open) : GraphEqual::scalar_equal(a, b, ops);
            } else {
                same = _comparison().same(a, b, ops, _cur);
            }
            if (!same) {
                // the two texts one after the other: each ends with the open
                // values read again (GraphText::part)
                const std::string_view* n = _resolve(names);
                views.open->check();
                const std::string before = GraphText::part(a, ops, n, names.count, views, _cur, _written[0], changes, _told);
                const std::string after = GraphText::part(b, ops, n, names.count, views, _cur, _written[1], changes, _told);
                _change(end, before, after);
            }
        }

        bool GraphDiff::_step(Frame& fr) {
            GraphOpen& open = *views.open;
            switch (fr.kind) {
                case K_record:
                    while (fr.i < fr.nx) {
                        open.check();   // the field's place: under the open values (DESIGN 1514)
                        _resume(fr.again);
                        const GraphItem it = _items[fr.m_items + fr.i++];
                        const size_t end = _path.at(fr.end, std::string_view(it.name, it.name_len));
                        _cur = it.views;
                        if (_begin(it.a, it.b, it.ops, GraphNames{nullptr, it.names, it.names_count}, end)) {
                            return true;
                        }
                    }
                    return false;
                case K_indexed:
                    for (;;) {
                        if (fr.elem) {
                            open.close(2);   // the pair done: nothing reads it again
                            fr.elem = false;
                        }
                        open.check();   // the containers' places: under the open values
                        _resume(fr.again);
                        // the counts read again: the program's code may have changed either
                        const bool fixed = fr.ops->kind == ValueKind::fixed;
                        const size_t nx = fixed ? fr.ops->fixed_count : fr.ops->count(fr.a);
                        const size_t ny = fixed ? fr.ops->fixed_count : fr.ops->count(fr.b);
                        if (fr.i >= std::max(nx, ny)) {
                            return false;
                        }
                        const size_t i = fr.i++;
                        const size_t end = _path.at(fr.end, i);
                        const ValueOps* e = nullptr;
                        if (i >= nx || i >= ny) {
                            // one side's element alone, written: open while
                            // its text is made (its describe, its getters, a
                            // leaf's own text are the program's code, and the
                            // text walk reads it again after them)
                            const bool in_b = i >= nx;
                            const void* c = in_b ? fr.b : fr.a;
                            const void* v = fr.ops->element_of(c, i, &e);
                            const bool opens = graph_reread(e);
                            if (opens) {
                                open.element(c, fr.ops, i, v, in_b ? ny : nx);
                            }
                            const std::string t = _text(in_b ? 1 : 0, v, e, fr.views, fr.names);
                            if (opens) {
                                open.close(1);
                            }
                            if (in_b) {
                                _change(end, "(none)", t);
                            } else {
                                _change(end, t, "(none)");
                            }
                        } else {
                            const void* x = fr.ops->element_of(fr.a, i, &e);
                            const void* y = fr.ops->element_of(fr.b, i, &e);
                            _cur = fr.views;
                            if (graph_reread_pair(fr.views, e)) {
                                // open while they are compared: the program's
                                // code there may move them
                                open.element(fr.a, fr.ops, i, x, nx);
                                open.element(fr.b, fr.ops, i, y, ny);
                                fr.elem = true;
                            }
                            if (_begin(x, y, e, fr.names, end)) {
                                return true;
                            }
                        }
                    }
                case K_kept_list: {
                    const ValueOps* in = graph_part_ops(fr.ops->inner());
                    while (fr.i < std::max(fr.nx, fr.ny)) {
                        open.check();   // the kept places: under the open values
                        _resume(fr.again);
                        const size_t i = fr.i++;
                        const GraphItem it = _items[fr.m_items + i];
                        const size_t end = _path.at(fr.end, i);
                        if (i >= fr.nx) {
                            _change(end, "(none)", _text(1, it.b, in, fr.views, fr.names));
                        } else if (i >= fr.ny) {
                            _change(end, _text(0, it.a, in, fr.views, fr.names), "(none)");
                        } else {
                            _cur = fr.views;
                            open.check();
                            if (_begin(it.a, it.b, in, fr.names, end)) {
                                return true;
                            }
                        }
                    }
                    return false;
                }
                case K_kept_map: {
                    // merged in order of the keys' texts, as _map has them
                    const ValueOps* in = graph_part_ops(fr.ops->inner());
                    auto key_of = [&](size_t k) {
                        const GraphItem& it = _items[fr.m_items + k];
                        return std::string_view(_keys).substr(it.key, it.key_len);
                    };
                    while (fr.i < fr.nx || fr.j < fr.ny) {
                        open.check();   // the kept places: under the open values
                        _resume(fr.again);
                        const size_t jb = fr.nx + fr.j;
                        if (fr.i == fr.nx || (fr.j < fr.ny && key_of(jb) < key_of(fr.i))) {
                            const size_t end = _path.at(fr.end, key_of(jb));
                            _change(end, "(none)", _text(1, _items[fr.m_items + jb].a, in, fr.views, fr.names));
                            ++fr.j;
                            continue;
                        }
                        const size_t ia = fr.i++;
                        const size_t end = _path.at(fr.end, key_of(ia));
                        if (fr.j < fr.ny && key_of(jb) == key_of(ia)) {
                            ++fr.j;
                            _cur = fr.views;
                            open.check();
                            if (_begin(_items[fr.m_items + ia].a, _items[fr.m_items + jb].a, in, fr.names, end)) {
                                return true;
                            }
                        } else {
                            _change(end, _text(0, _items[fr.m_items + ia].a, in, fr.views, fr.names), "(none)");
                        }
                    }
                    return false;
                }
            }
            return false;
        }

        // Whether a value of in, reached by value (an element of a vector or
        // a deque, an optional's value, a variant's alternative), is opened
        // while clone copies it: one with parts, which the program's code
        // may run inside; a leaf is read once and written once (its own text
        // or JSON counted as the program's code before the next test), a
        // pointer's object held
        static bool clone_reread(const ValueOps* in) noexcept {
            return in->kind != ValueKind::pointer && !graph_leaf(in);
        }

        void GraphClone::copy(void* dst, const void* src, const ValueOps* ops) {
            _by_places = graph_walks_by_places;
            _cur = views.root;
            _run(dst, src, ops, false);
        }

        void GraphClone::fill() {
            while (!_pending.empty()) {
                const Pending next = _pending.back();
                _pending.pop_back();
                if (next.dst) {
                    _cur = views.root;   // an object: under the call's view alone
                    _run(next.dst, next.src, next.ops, true);
                }
            }
        }

        void GraphClone::_run(void* dst, const void* src, const ValueOps* ops, bool object) {
            const size_t bottom = _frames.size();
            if (!_begin(dst, src, ops, object)) {
                return;
            }
            for (;;) {
                Frame& f = _frames.top();
                if (_step(f)) {
                    continue;
                }
                views.open->close(size_t(f.opened) + f.elem);   // each read again first if the program's code ran
                _items.resize(f.m_items);
                _kept.resize(f.m_kept);
                _dsts.resize(f.m_dsts);
                _entries.resize(f.m_entries);
                _keys.resize(f.m_keys);
                _frames.pop();
                if (_frames.size() == bottom) {
                    return;
                }
            }
        }

        auto GraphClone::_push(Kind kind, void* dst, const void* src, const ValueOps* ops) -> Frame& {
            Frame& f = _frames.push();
            f.kind = kind;
            f.phase = kind == K_read ? P_read : P_parts;
            f.eager = false;
            f.by_index = false;
            f.reread = false;
            f.opened = 0;
            f.elem = 0;
            f.dst = dst;
            f.src = src;
            f.ops = ops;
            f.i = 0;
            f.n = 0;
            f.parts = 0;
            f.mark = 0;
            f.staged = nullptr;
            f.views = _cur;
            f.commit = nullptr;
            f.m_items = _items.size();
            f.m_kept = _kept.size();
            f.m_dsts = _dsts.size();
            f.m_entries = _entries.size();
            f.m_keys = _keys.size();
            return f;
        }

        auto GraphClone::_made_before(MadeKey key, const tracked_ptr<const void>& source, const ValueOps* type) noexcept -> Made* {
            auto it = _made.find(key);
            if (it == _made.end()) {
                // a copy of the object as the whole object it is (the type
                // it was made as) serves a pointer to its base or its first
                // member at its address too: laid out as the original, which
                // such a pointer leads to
                const std::type_info& whole = source.type();
                if (sgcl::detail::same_type(whole, *type->type_id)) [[likely]] {
                    return nullptr;
                }
                key.type = views.types->find(whole);
                if (key.type == GraphTypes::None || (it = _made.find(key)) == _made.end()) {
                    return nullptr;
                }
            }
            return &it->second;
        }

        auto GraphClone::_waiting(Made& m, const void* object) noexcept -> Pending* {
            if (m.pending < _pending.size() && _pending[m.pending].src == object && _pending[m.pending].dst) {
                return &_pending[m.pending];
            }
            return nullptr;
        }

        bool GraphClone::_begin(void* dst, const void* src, const ValueOps* ops, bool object) {
            GraphOpen& open = *views.open;
            uint8_t opened = object && open.object() ? 1 : 0;   // held: the open values below not read again inside
            const bool pushed = _chain(dst, src, ops, opened);
            if (opened) [[unlikely]] {
                if (pushed) {
                    _frames.top().opened += opened;   // the frame of what they hold closes them
                } else {
                    open.close(opened);
                }
            }
            return pushed;
        }

        bool GraphClone::_chain(void* dst, const void* src, const ValueOps* ops, uint8_t& opened) {
            GraphOpen& open = *views.open;
            if (graph_is_object_part(ops)) [[unlikely]] {
                // a pointer element kept by its object, held (graph_kept)
                ops = graph_untagged(ops);
                if (!src) {
                    ops->reset(dst);
                    return false;
                }
                if (!_pointer(dst, src, ops, src, nullptr, opened)) {
                    return false;
                }
            }
            for (;;) {
                switch (ops->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::enumeration:
                    case ValueKind::unsigned_integer:
                    case ValueKind::floating:
                    case ValueKind::string:
                    case ValueKind::text:
                    case ValueKind::json:
                    case ValueKind::custom_json:
                        _scalar(dst, src, ops);
                        return false;
                    case ValueKind::optional: {
                        if (!ops->has_value(src)) {
                            ops->reset(dst);
                            return false;
                        }
                        void* d = ops->emplace(dst);
                        const void* s = ops->value(src);
                        if (clone_reread(ops->inner())) {
                            // open while what it holds is copied (DESIGN 1514): the
                            // source's, and the copy's
                            open.optional(src, ops, s);
                            open.optional(dst, ops, d);
                            opened += 2;
                        }
                        dst = d;
                        src = s;
                        ops = ops->inner();
                        continue;
                    }
                    case ValueKind::pointer:
                        if (!ops->has_value(src)) {
                            ops->reset(dst);
                            return false;
                        }
                        if (!_pointer(dst, src, ops, ops->value(src), src, opened)) {
                            return false;
                        }
                        continue;
                    case ValueKind::fixed:
                    case ValueKind::tuple: {
                        // the elements lie in the value: their places stand
                        // while its own place does (the tests before each)
                        Frame& f = _push(K_parts, dst, src, ops);
                        for (size_t i = 0; i < ops->fixed_count; ++i) {
                            const ValueOps* e = nullptr;
                            const ValueOps* e2 = nullptr;
                            const void* s = ops->element_of(src, i, &e);
                            void* d = ops->element(dst, i, &e2);
                            _items.push_back(GraphPair{d, s, e, _cur});
                        }
                        f.parts = ops->fixed_count;
                        return true;
                    }
                    case ValueKind::record:
                        _record(dst, src, ops);
                        return true;
                    case ValueKind::variant: {
                        const ValueOps* a = nullptr;
                        const size_t index = ops->index(src);
                        const void* v = ops->alternative(src, &a);
                        const ValueOps* b = nullptr;
                        void* w = ops->emplace_alternative(dst, index, &b);
                        if (!v || !w) {
                            return false;
                        }
                        if (clone_reread(a)) {
                            open.variant(src, ops, index, v);   // open while its alternative is copied
                            open.variant(dst, ops, index, w);
                            opened += 2;
                        }
                        dst = w;
                        src = v;
                        ops = a;
                        continue;
                    }
                    default:
                        return _container(dst, src, ops);
                }
            }
        }

        bool GraphClone::_pointer(void*& dst, const void*& src, const ValueOps*& ops, const void* object, const void* place, uint8_t& opened) {
            const MadeKey key{uintptr_t(object), views.types->of(ops->inner())};
            const tracked_ptr<const void> source = place ? ops->pointer_of(place) : tracked_ptr<const void>(object);
            if (Made* made = _made_before(key, source, ops->inner())) {
                ops->adopt(dst, made->copy);   // shared in the copy as in the value
                // while a set's elements are filled, an object made before
                // and waiting is filled now: the set sees it whole
                Pending* w = _eager > 0 ? _waiting(*made, object) : nullptr;
                if (!w) {
                    return false;
                }
                const Pending p = *w;
                w->dst = nullptr;
                made->pending = NotPending;
                dst = p.dst;
                src = p.src;
                ops = p.ops;
            } else {
                void* fresh = ops->emplace(dst);
                if (_eager == 0) {
                    // an object stays where it is made: filled after, from
                    // fill()'s list (a list of a million nodes is not a
                    // million levels)
                    _made.try_emplace(key, Made{ops->pointer_of(dst), source, _pending.size()});
                    _pending.push_back(Pending{fresh, object, ops->inner()});
                    return false;
                }
                _made.try_emplace(key, Made{ops->pointer_of(dst), source, NotPending});
                dst = fresh;
                src = object;
                ops = ops->inner();
            }
            _cur = views.root;   // an object: under the call's view alone
            opened += views.open->object() ? 1 : 0;   // held: the open values below not read again inside
            return true;
        }

        void GraphClone::_scalar(void* dst, const void* src, const ValueOps* ops) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    ops->set_bool(dst, ops->get_bool(src));
                    return;
                case ValueKind::signed_integer:
                    ops->set_int(dst, ops->get_int(src));   // its own value, which it holds
                    return;
                case ValueKind::enumeration:
                    // the value as it is, for every underlying type: a 64-bit
                    // unsigned type's of 2^63 or more is no int64, refused by
                    // set_int and taken whole as the unsigned number it is
                    // (DESIGN 1565, round 4)
                    if (!ops->set_int(dst, ops->get_int(src))) [[unlikely]] {
                        graph_enum_unsigned(dst, src, ops);
                    }
                    return;
                case ValueKind::unsigned_integer:
                    ops->set_uint(dst, ops->get_uint(src));
                    return;
                case ValueKind::floating:
                    ops->set_double(dst, ops->get_double(src));
                    return;
                case ValueKind::string:
                    ops->set_text(dst, ops->get_text(src).as_string_view());
                    return;
                case ValueKind::text:
                    views.open->ran();   // the type's own to_text and from_text: the program's code
                    ops->set_text(dst, ops->get_text(src).as_string_view());
                    return;
                case ValueKind::custom_json:
                    views.open->ran();   // the type's own to_json and from_json
                    ops->from_json(dst, ops->to_json(src));
                    return;
                default:
                    ops->from_json(dst, ops->to_json(src));
                    return;
            }
        }

        const MapperTable& GraphClone::_table(const void* p, const ValueOps* ops, field_list& scratch) {
            if (ops->per_object && !(_cur && find_view(_cur, ops))) [[unlikely]] {
                views.open->ran();   // the type's describe on this object: the program's code
            }
            return graph_table(p, ops, _cur, scratch);
        }

        SGCL_NOINLINE void GraphClone::_record(void* dst, const void* src, const ValueOps* ops) {
            GraphOpen& open = *views.open;
            Frame& f = _push(K_parts, dst, src, ops);
            field_list fs, fd;
            const MapperTable& s = _table(src, ops, fs);
            open.check();   // the record's place and the copy's: under the open values (DESIGN 1514)
            const MapperTable& d = _table(dst, ops, fd);
            open.check();
            if (writes_value_form(s)) [[unlikely]] {
                // the value form's value copied, given to its setter
                if (d.value_form && d.value_form->set) {
                    const ValueOps* o = nullptr;
                    const ViewLink* below = _cur;
                    const void* v = graph_value_form(views, s, src, ops, o, below);
                    open.check();
                    _items.push_back(GraphPair{dst, v, o, below, _settable(*d.value_form, {})});
                }
                f.parts = _items.size() - f.m_items;
                return;
            }
            for (size_t i = 0; i < s.size() && i < d.size(); ++i) {
                if ((s[i].flags & NoGet) || (d[i].flags & NoSet)) [[unlikely]] {
                    continue;   // what the mapper cannot read or write
                }
                const ValueOps* o = nullptr;
                open.check();
                const void* v = graph_entry(views, s, s[i], src, o);
                open.check();   // a getter: the program's code
                const ViewLink* below = graph_below(views, _cur, s, s[i]);
                if (!(d[i].flags & SetsThrough)) [[likely]] {
                    _items.push_back(GraphPair{d[i].at(dst), v, o, below});
                    continue;
                }
                const MapperAccessor& a = d.accessors[d[i].accessor - 1];
                if (a.set_place) {
                    open.ran();   // the setter giving the place: the program's code
                    const void* at = a.set_place(a.set_fn, dst);
                    open.check();
                    _items.push_back(GraphPair{at, v, o, below});
                } else {
                    _items.push_back(GraphPair{dst, v, o, below, _settable(a, d[i].name)});
                }
            }
            f.parts = _items.size() - f.m_items;
            if (auto us = FieldAccess::unknown(s, src)) {
                if (auto ud = FieldAccess::unknown(d, dst)) {
                    *ud = *us;
                }
            }
        }

        // Whether the copy of a container is made in place and its elements
        // then filled where they lie: a vector, a deque or a list of the
        // library's or std's. A container of the program's own may give
        // elements that are no places to fill, its iterator's, a temporary,
        // or one place for several equal ones, so its copy is staged and
        // taken whole, as that of a set is (DESIGN 1657)
        static bool graph_filled_in_place(const ValueOps* ops) noexcept {
            return ops->in_place && ops->own_iteration;
        }

        SGCL_NOINLINE bool GraphClone::_container(void* dst, const void* src, const ValueOps* ops) {
            const ValueOps* in = ops->inner();
            const bool set = ops->kind == ValueKind::set;
            const bool map = ops->kind == ValueKind::map;
            const bool leaf = graph_leaf(in);
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                _kept.push_back(k);
                if (map) {
                    _entries.push_back(GraphKey{_keys.size(), key.size(), nullptr});
                    _keys.append(key);
                }
            };
            if (graph_indexed(ops)) {
                if (leaf || in->kind == ValueKind::pointer) {
                    // without parts: each copied inside the copy's call, by its
                    // index, the count read again before it
                    Frame& f = _push(K_read, dst, src, ops);
                    f.by_index = true;
                    f.reread = leaf && graph_runs_program(in);   // else no code of the program runs among them
                    f.n = ops->count(src);
                    return true;
                }
                // by index, the copy made with as many elements first: in place,
                // or in a block moved in after
                Frame& f = _push(K_indexed, dst, src, ops);
                f.n = ops->count(src);
                f.mark = views.open->epoch();
                if (graph_filled_in_place(ops)) {
                    _defaults(dst, ops, f.n, false);
                } else {
                    _stages.push_back(tracked_ptr<const void>());
                    f.staged = ops->stage(f.n, _stages.back());
                }
                return true;
            }
            if ((leaf ? !graph_runs_program(in) : in->kind == ValueKind::pointer && !set) && !graph_keys_run_program(ops)) {
                // without parts and with no code of the program to run: their
                // places gathered (a pointer element's object held), then each
                // copied inside the copy's call, which runs none of it either
                Frame& f = _push(K_read, dst, src, ops);
                graph_keep(views, src, ops, nullptr, false, keep);
                f.n = _kept.size() - f.m_kept;
                return true;
            }
            if (leaf || graph_by_calls(_by_places)) {
                _by_calls(dst, src, ops);
                return false;
            }
            // past the thread's stack: the elements kept (a pointer element by
            // its object, held; one by value by its place: the stated limit),
            // filled from a frame
            Frame& f = _push(K_kept, dst, src, ops);
            graph_keep(views, src, ops, nullptr, false, keep);
            f.n = _kept.size() - f.m_kept;
            if (graph_filled_in_place(ops)) {   // the copy's places: see _by_calls
                _defaults(dst, ops, f.n, true);
            } else {
                _stages.push_back(tracked_ptr<const void>());
                f.staged = ops->stage(f.n, _stages.back());
            }
            if (set) {
                ++_eager;
                f.eager = true;
            }
            return true;
        }

        SGCL_NOINLINE void GraphClone::_by_calls(void* dst, const void* src, const ValueOps* ops) {
            GraphOpen& open = *views.open;
            const size_t n = ops->count(src);
            const size_t m_dsts = _dsts.size();
            const size_t m_entries = _entries.size();
            const size_t m_keys = _keys.size();
            void* block = nullptr;
            if (!graph_filled_in_place(ops)) {
                _stages.push_back(tracked_ptr<const void>());
                block = ops->stage(n, _stages.back());
            } else {
                _defaults(dst, ops, n, true);
            }
            const bool set = ops->kind == ValueKind::set;
            if (set) {
                ++_eager;
            }
            // the element core's checked walk gives copied into the copy's
            // next place, by a call that runs the program's code (a getter, a
            // type's own text), or under keys whose texts are the program's: a
            // node container's nodes held for the call, an element erased
            // meanwhile passed over, one added not given, the open values read
            // again after each element (the container lies under them) and
            // after each key's text of the program's, before core goes on
            // (package 1560). Where graph_walk_code(flat) finds none of the
            // program's code in reading an element that is a leaf or a record
            // of leaves, core's walk: the copy's elements were made before the
            // walk (stage, _defaults) and are moved in after it, and a leaf's
            // copy is the library's assignment, so no constructor, assignment
            // or destructor of the program's types runs inside it; an element
            // holding a record, a container or an optional is copied by the
            // checked walk, whose copy makes the program's values there
            struct Ctx {
                GraphClone* g;
                const ValueOps* in;
                const ViewLink* views;
                char* block;
                size_t stride;
                size_t dsts;
                size_t n;
                size_t k;

                void room() const {
                    if (k >= n) {
                        _grew();   // more than the copy was made for: an element added ahead (DESIGN 1508)
                    }
                }

                void one(const void* e) {
                    void* d = block ? static_cast<void*>(block + k * stride) : g->_dsts[dsts + k];
                    ++k;
                    g->_cur = views;
                    if (graph_leaf(in)) {
                        g->_scalar(d, e, in);
                    } else {
                        g->_run(d, e, in, false);
                    }
                    g->views.open->check();
                }
            } ctx{this, ops->inner(), _cur, static_cast<char*>(block), ops->stage_stride, m_dsts, n, 0};
            if (ops->kind == ValueKind::map) {
                graph_entries_own(open, src, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    x->g->views.open->check();   // the entry's value: under the open values
                    x->room();
                    x->g->_entries.push_back(GraphKey{x->g->_keys.size(), key.size(), nullptr});
                    x->g->_keys.append(key);
                    x->one(v);
                    return true;
                }, graph_walk_code(views, src, ops, _cur, true));
            } else {
                graph_for_each(open, src, ops, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    x->room();
                    x->one(e);
                    return true;
                }, graph_walk_code(views, src, ops, _cur, true));
            }
            _cur = ctx.views;
            if (set) {
                --_eager;
            }
            if (ctx.k != n && ops->in_place && !ops->elements_by_value) {
                _changed();   // a list: one erased ahead; a copy in place would keep a default element
            }
            if (block) {
                open.check();   // the source's and the copy's places: under the open values
                if (ops->hashed && (ops->concurrent || ops->element_hold != ElementHold::node) && ops->count(src) > ctx.k) {
                    // a hashed container walked on its own iteration has no
                    // ahead: a growth relinks its chain, and the iteration may
                    // have passed over elements that stand in it (DESIGN 1508,
                    // review R2): std's, a program's, a concurrent set's. The
                    // library's, its nodes held for the walk (core's checked
                    // walk) or walked where no code of the program runs (core's
                    // walk), gave each node it held, an element added not given,
                    // as a list's and a sorted container's walk do (DESIGN 1568,
                    // core's concurrent mark)
                    _grew();
                }
                _move_in(dst, ops, block, m_entries, ctx.k);   // what the iteration gave: an element erased ahead passed over
                _stages.pop_back();
            }
            _dsts.resize(m_dsts);
            _entries.resize(m_entries);
            _keys.resize(m_keys);
        }

        void GraphClone::_defaults(void* dst, const ValueOps* ops, size_t n, bool places) {
            struct Count {
                size_t next;
                size_t n;
            } cc{0, n};
            ops->read_elements(dst, &cc, [](void* c) {
                auto* x = static_cast<Count*>(c);
                if (x->next >= x->n) {
                    return false;
                }
                ++x->next;
                return true;
            }, [](void*, void*) {
                return true;
            }, nullptr);
            if (!places) {
                return;
            }
            struct Gather {
                GraphClone* g;
                size_t left;
            } gc{this, n};
            // the copy's places: of the library's or std's sequence in place
            // (vector, deque, list) the iteration runs none of the program's
            // code, nor does the callback: core's walk (package 1560)
            ops->for_each(dst, &gc, [](void* c, const void* e) {
                auto* x = static_cast<Gather*>(c);
                if (x->left == 0) {
                    return false;
                }
                --x->left;
                x->g->_dsts.push_back(const_cast<void*>(e));
                return true;
            });
        }

        bool GraphClone::_step(Frame& f) {
            GraphOpen& open = *views.open;
            switch (f.kind) {
                case K_indexed:
                    return _indexed(f);
                case K_read:
                    if (f.phase == P_read) {
                        f.mark = _pending.size();
                        _read(f);
                        f.i = f.mark;
                        f.phase = P_made;
                    }
                    // the objects the call made (and the ones made before it
                    // adopted), filled now while a set's elements are filled
                    if (_eager == 0) {
                        return false;
                    }
                    while (f.i < _pending.size()) {
                        Pending& w = _pending[f.i++];
                        if (!w.dst) {
                            continue;
                        }
                        const Pending p = w;
                        w.dst = nullptr;
                        _cur = views.root;   // an object: under the call's view alone
                        if (_begin(p.dst, p.src, p.ops, true)) {
                            return true;
                        }
                    }
                    _pending.resize(f.mark);
                    return false;
                case K_kept:
                    if (f.phase == P_parts) {
                        while (f.i < f.n) {
                            open.check();   // the copy's place: under the open values
                            const size_t k = f.i++;
                            const GraphKeptPart part = _kept[f.m_kept + k];
                            void* d = f.staged ? static_cast<void*>(static_cast<char*>(f.staged) + k * f.ops->stage_stride) : _dsts[f.m_dsts + k];
                            _cur = f.views;
                            if (_begin(d, part.at, part.ops)) {
                                return true;
                            }
                        }
                        if (!f.staged) {
                            return false;
                        }
                        f.phase = P_take;
                    }
                    _take(f);
                    return false;
                default:   // K_parts, K_commit
                    while (f.i < f.parts) {
                        open.check();   // the part's place and the copy's: under the open values
                        const GraphPair t = _items[f.m_items + f.i++];
                        if (t.commit) [[unlikely]] {
                            _make(t);
                            return true;
                        }
                        _cur = t.views;
                        if (_begin(const_cast<void*>(t.a), t.b, t.ops)) {
                            return true;
                        }
                    }
                    if (f.kind == K_commit) [[unlikely]] {
                        _commit(f);
                    }
                    return false;
            }
            return false;
        }

        bool GraphClone::_indexed(Frame& f) {
            GraphOpen& open = *views.open;
            for (;;) {
                if (f.elem) {
                    open.close(f.elem);   // the element done: nothing reads it again
                    f.elem = 0;
                }
                if (f.i >= f.n) {
                    break;
                }
                open.check();   // the container's place and the copy's: under the open values (DESIGN 1514)
                if (open.epoch() != f.mark) {
                    // the program's code ran, while the element before was
                    // open (counted): the count read again
                    if (f.ops->count(f.src) != f.n) {
                        _changed();   // the copy was made with n elements
                    }
                    f.mark = open.epoch();
                }
                const size_t i = f.i++;
                const ValueOps* eo = nullptr;
                const void* e = f.ops->element_of(f.src, i, &eo);
                void* d;
                if (f.staged) {
                    d = static_cast<char*>(f.staged) + i * f.ops->stage_stride;
                } else {
                    const ValueOps* x = nullptr;
                    d = const_cast<void*>(f.ops->element_of(f.dst, i, &x));
                }
                // open while it is copied: the program's code there may move
                // it, or the copy's element (a block of the walk's stands)
                open.element(f.src, f.ops, i, e, f.n);
                f.elem = 1;
                if (!f.staged) {
                    open.element(f.dst, f.ops, i, d, f.n);
                    f.elem = 2;
                }
                _cur = f.views;
                if (_begin(d, e, eo)) {
                    return true;
                }
            }
            if (f.staged) {
                _take(f);
            }
            return false;
        }

        void GraphClone::_read(Frame& f) {
            struct Ctx {
                GraphClone* g;
                Frame* f;
                size_t next;
            } ctx{this, &f, 0};
            if (f.ops->kind == ValueKind::map) {
                f.ops->read_entries(f.dst, &ctx, [](void* c, std::string_view& key) {
                    auto* x = static_cast<Ctx*>(c);
                    if (x->next >= x->f->n) {
                        return false;
                    }
                    const GraphKey k = x->g->_entries[x->f->m_entries + x->next];
                    key = std::string_view(x->g->_keys).substr(k.at, k.len);
                    return true;
                }, [](void* c, void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    const GraphKeptPart part = x->g->_kept[x->f->m_kept + x->next++];
                    x->g->_shallow(v, part.at, part.ops);
                    return true;
                });
                return;
            }
            f.ops->read_elements(f.dst, &ctx, [](void* c) {
                auto* x = static_cast<Ctx*>(c);
                if (!x->f->ops->own_iteration) [[unlikely]] {
                    // a program's own container in place: more() follows its
                    // clear and each add, the open values read again before a
                    // source's place is read (DESIGN 1568)
                    x->g->views.open->ran();
                    x->g->views.open->check();
                }
                if (x->next >= x->f->n) {
                    return false;
                }
                if (x->f->reread) {
                    x->g->views.open->check();   // the container's place: under the open values
                    if (x->f->ops->count(x->f->src) != x->f->n) {
                        _changed();   // the copy is made with n elements
                    }
                }
                return true;
            }, [](void* c, void* e) {
                auto* x = static_cast<Ctx*>(c);
                const size_t k = x->next++;
                if (x->f->by_index) {
                    const ValueOps* eo = nullptr;
                    const void* s = x->f->ops->element_of(x->f->src, k, &eo);
                    x->g->_shallow(e, s, eo);
                } else {
                    const GraphKeptPart part = x->g->_kept[x->f->m_kept + k];
                    x->g->_shallow(e, part.at, part.ops);
                }
                return true;
            }, f.ops->own_iteration ? nullptr : +[](void* c) {
                // a program's own container: core's test after its code that
                // no more() follows (built apart or gathered; DESIGN 1568), the
                // open values read again before a source's place is read
                auto* x = static_cast<Ctx*>(c);
                x->g->views.open->ran();
                x->g->views.open->check();
                return true;
            });
        }

        void GraphClone::_shallow(void* dst, const void* src, const ValueOps* ops) {
            const void* object = nullptr;
            const void* place = nullptr;
            if (graph_is_object_part(ops)) {
                ops = graph_untagged(ops);
                object = src;
                if (!object) {
                    ops->reset(dst);
                    return;
                }
            } else if (ops->kind != ValueKind::pointer) {
                _scalar(dst, src, ops);
                return;
            } else {
                if (!ops->has_value(src)) {
                    ops->reset(dst);
                    return;
                }
                object = ops->value(src);
                place = src;
            }
            const MadeKey key{uintptr_t(object), views.types->of(ops->inner())};
            const tracked_ptr<const void> source = place ? ops->pointer_of(place) : tracked_ptr<const void>(object);
            if (Made* made = _made_before(key, source, ops->inner())) {
                ops->adopt(dst, made->copy);
                if (_eager > 0) {
                    if (Pending* w = _waiting(*made, object)) {
                        const Pending p = *w;
                        w->dst = nullptr;
                        made->pending = _pending.size();
                        _pending.push_back(p);
                    }
                }
                return;
            }
            void* fresh = ops->emplace(dst);
            _made.try_emplace(key, Made{ops->pointer_of(dst), source, _pending.size()});
            _pending.push_back(Pending{fresh, object, ops->inner()});
        }

        void GraphClone::_take(Frame& f) {
            views.open->check();   // the copy's place: under the open values
            if (f.eager) {
                --_eager;
                f.eager = false;
            }
            _move_in(f.dst, f.ops, f.staged, f.m_entries, f.n);
            _stages.pop_back();
        }

        void GraphClone::_move_in(void* dst, const ValueOps* ops, void* block, size_t entries, size_t n) {
            GraphOpen& open = *views.open;
            if (ops->kind != ValueKind::map) {
                if (ops->take_checked) [[unlikely]] {
                    // a program's own container: its clear, push_back, insert or
                    // constructor its code, the open values' test after each,
                    // which throws before core touches the container again
                    // (DESIGN 1563, package 1560); the test never answers false
                    ops->take_checked(dst, block, n, &open, &graph_open_check);
                    return;
                }
                ops->take(dst, block, n);   // the library's or std's: no code of the program but a set's comparison, below
                const ValueOps* in = ops->inner();
                if (ops->kind == ValueKind::set && !(graph_leaf(in) && !graph_runs_program(in))) {
                    // a set's take orders or hashes each element by the
                    // program's comparison: its code (RULES 14, pitfall 35)
                    open.ran();
                    open.check();
                }
                return;
            }
            // core makes each key again from its text (a key type's own
            // from_text: the program's code) and puts it into a map of its own
            // (a program's map: its insertion its code; a hash or an order of
            // the program's) between two calls of the key callback, then
            // assigns the map after the last: the open values are read again
            // at each call after the first, so that core goes on and assigns
            // only while they stand, and once more after the assignment
            // (DESIGN 1508, review R1). The test throws from the callback:
            // its false would mean no more keys, and core would assign the
            // map built apart (DESIGN 1562; package 1560 for a program's map
            // and the program's hash or order)
            struct Keys {
                GraphClone* g;
                size_t first;
                size_t next;
                size_t end;
                bool program;
            } kc{this, entries, entries, entries + n, graph_keys_run_program(ops) || !ops->own_iteration || ops->calls_program};
            const EntryStatus st = ops->take_entries(dst, &kc, [](void* c, std::string_view& key) {
                auto* x = static_cast<Keys*>(c);
                if (x->program && x->next != x->first) [[unlikely]] {
                    x->g->views.open->ran();   // the last key's from_text and its put
                    x->g->views.open->check();
                }
                if (x->next >= x->end) {
                    return false;
                }
                const GraphKey k = x->g->_entries[x->next++];
                key = std::string_view(x->g->_keys).substr(k.at, k.len);
                return true;
            }, block);
            if (st != EntryStatus::done) [[unlikely]] {
                _refused(kc.next > entries ? kc.next - 1 : entries);   // the key core was given last
            }
            if (kc.program) [[unlikely]] {
                open.ran();   // the map's assignment, its keys' destructors
                open.check();
            }
        }

        void GraphClone::_refused(size_t entry) {
            const GraphKey k = _entries[entry];
            throw invalid_argument("clone: the text \"" + escape_controls(std::string_view(_keys).substr(k.at, k.len)) + "\" a map's key gave does not read back as a key of its type");
        }

        void GraphClone::_make(const GraphPair& t) {
            tracked_ptr<void> made = t.commit->make();
            void* value = made.get();
            _stages.push_back(std::move(made));
            Frame& c = _push(K_commit, const_cast<void*>(t.a), t.b, t.ops);
            c.staged = value;
            c.commit = t.commit;
            _items.push_back(GraphPair{value, t.b, t.ops, t.views});
            c.parts = 1;
        }

        const MapperAccessor* GraphClone::_settable(const MapperAccessor& a, std::string_view name) {
            if (!a.make || !a.set_from) [[unlikely]] {
                throw invalid_argument(name.empty() ? std::string("a value form takes a value the tools over object graphs cannot make (no default constructor, or not movable)")
                                                    : "the entry \"" + std::string(name) + "\" takes a value the tools over object graphs cannot make (no default constructor, or not movable)");
            }
            return &a;
        }

        void GraphClone::_commit(Frame& f) {
            GraphOpen& open = *views.open;
            open.check();   // the record given the value: under the open values
            open.ran();     // the setter: the program's code
            std::string why;
            const int r = f.commit->set_from(f.commit->set_fn, f.dst, f.staged, &why);
            _stages.pop_back();
            if (r != SetDone) [[unlikely]] {
                throw invalid_argument(r == SetRefused ? why : "a setter of " + std::string(f.ops->type) + " did not take the copy of the value");
            }
        }

        void GraphClone::_changed() {
            throw logic_error("clone: a container was changed by the program's code while it was walked");
        }

        void GraphClone::_grew() {
            throw logic_error("clone: a container grew while it was copied");
        }

        void GraphValidate::walk(const void* p, const ValueOps* ops) {
            _cur = views.root;
            _by_places = graph_walks_by_places;
            _run(p, ops, 0);
        }

        void GraphValidate::_run(const void* p, const ValueOps* ops, size_t end) {
            const size_t bottom = _frames.size();
            if (!_begin(p, ops, end)) {
                return;
            }
            for (;;) {
                Frame& fr = _frames.top();
                if (_step(fr)) {
                    continue;
                }
                _items.resize(fr.m_items);
                _fails.resize(fr.m_fails);
                _keys.resize(fr.m_keys);
                views.open->close(fr.opened + (fr.elem ? 1 : 0));
                _frames.pop();
                if (_frames.size() == bottom) {
                    return;
                }
            }
        }

        auto GraphValidate::_push(Kind kind, size_t end) -> Frame& {
            Frame& fr = _frames.push();
            fr.kind = kind;
            fr.end = end;
            fr.i = 0;
            fr.n = 0;
            fr.m_items = _items.size();
            fr.m_fails = _fails.size();
            fr.m_keys = _keys.size();
            fr.opened = 0;
            fr.elem = false;
            return fr;
        }

        bool GraphValidate::_first(const void* object, const ValueOps* type) {
            bool first;
            (void)_seen.emplace(object, nullptr, views.types->of(type), 0, first);
            return first;
        }

        bool GraphValidate::_begin(const void* p, const ValueOps* ops, size_t end) {
            uint8_t opened = 0;
            const bool pushed = _chain(p, ops, end, opened);
            if (opened) [[unlikely]] {
                if (pushed) {
                    _frames.top().opened += opened;   // the frame of what they hold closes them
                } else {
                    views.open->close(opened);
                }
            }
            return pushed;
        }

        bool GraphValidate::_chain(const void* p, const ValueOps* ops, size_t end, uint8_t& opened) {
            GraphOpen& open = *views.open;
            if (graph_is_object_part(ops)) [[unlikely]] {
                // a pointer element kept past the stack: its object, held
                ops = graph_untagged(ops)->inner();
                if (!p || !_first(p, ops)) {
                    return false;   // none, or an object checked once
                }
                _cur = views.root;   // an object: under the call's view alone
                opened += open.object() ? 1 : 0;   // held: the open values below not read again inside
            }
            for (;;) {
                if (const MapperTable* t = graph_form_inside(_cur, ops)) [[unlikely]] {
                    // a value form over a number, a text, a pair: the value it gives
                    const ValueOps* o = nullptr;
                    const ViewLink* below = _cur;
                    p = graph_value_form(views, *t, p, ops, o, below);
                    open.check();
                    ops = o;
                    _cur = below;
                    continue;
                }
                switch (ops->kind) {
                    case ValueKind::record:
                        _record(p, ops, end);
                        return true;
                    case ValueKind::pointer:
                        if (!ops->has_value(p)) {
                            return false;
                        }
                        if (!_first(ops->value(p), ops->inner())) {
                            return false;   // an object checked once
                        }
                        views.hold(p, ops);   // to the call's end: _seen knows it by its address
                        _cur = views.root;   // an object: under the call's view alone
                        p = ops->value(p);
                        ops = ops->inner();
                        opened += open.object() ? 1 : 0;   // held: the open values below not read again inside
                        continue;
                    case ValueKind::optional: {
                        if (!ops->has_value(p)) {
                            return false;
                        }
                        const void* v = ops->value(p);
                        if (graph_reread(ops->inner())) {
                            open.optional(p, ops, v);   // open while what it holds is walked (DESIGN 1514)
                            ++opened;
                        }
                        p = v;
                        ops = ops->inner();
                        continue;
                    }
                    case ValueKind::variant: {
                        const ValueOps* a = nullptr;
                        const size_t index = ops->index(p);
                        const void* v = ops->alternative(p, &a);
                        if (!v) {
                            return false;
                        }
                        if (graph_reread(a)) {
                            open.variant(p, ops, index, v);   // open while its alternative is walked
                            ++opened;
                        }
                        p = v;
                        ops = a;
                        continue;
                    }
                    case ValueKind::tuple: {
                        Frame& fr = _push(K_parts, end);
                        graph_parts(views, p, ops, _cur, [&](const GraphPart& part) {
                            _items.push_back(GraphItem{part.value, nullptr, part.ops, nullptr, 0, 0, 0, 0, 0, part.index, part.views});
                            return true;
                        });
                        fr.n = _items.size() - fr.m_items;
                        return true;
                    }
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set:
                    case ValueKind::map: {
                        if (graph_leaf(ops->inner()) && !graph_form_inside(_cur, ops->inner())) {
                            return false;   // numbers, texts: no field to check inside
                        }
                        if (graph_indexed(ops)) {
                            Frame& fr = _push(K_indexed, end);
                            fr.p = p;
                            fr.ops = ops;
                            fr.views = _cur;
                            return true;
                        }
                        if (!graph_by_calls(_by_places)) {
                            _kept(p, ops, end);
                            return true;
                        }
                        _by_calls(p, ops, end);
                        return false;
                    }
                    default:
                        return false;
                }
            }
        }

        SGCL_NOINLINE void GraphValidate::_kept(const void* p, const ValueOps* ops, size_t end) {
            Frame& fr = _push(K_kept, end);
            fr.p = p;
            fr.ops = ops;
            fr.views = _cur;
            size_t i = 0;
            auto keep = [&](const GraphKeptPart& k, std::string_view key) {
                _items.push_back(GraphItem{k.at, nullptr, k.ops, nullptr, 0, _keys.size(), key.size(), 0, 0, i++, nullptr});
                _keys.append(key);
            };
            graph_keep(views, p, ops, _cur, true, keep);
            fr.n = _items.size() - fr.m_items;
        }

        SGCL_NOINLINE void GraphValidate::_by_calls(const void* p, const ValueOps* ops, size_t end) {
            struct Ctx {
                GraphValidate* v;
                const ValueOps* in;
                const ViewLink* here;
                size_t end;
                size_t i;
            } ctx{this, ops->inner(), _cur, end, 0};
            if (ops->kind == ValueKind::map) {
                graph_for_each_entry(*views.open, p, ops, &ctx, [](void* c, std::string_view key, const void* v) {
                    auto* x = static_cast<Ctx*>(c);
                    x->v->views.open->check();
                    x->v->_cur = x->here;
                    x->v->_run(v, x->in, x->v->_path.at(x->end, key));
                    x->v->views.open->check();   // back into the iteration: the map under the open values
                    return true;
                }, true, graph_walk_code(views, p, ops, _cur, false));
            } else {
                // core's checked walk: a node container's nodes held, an
                // element the program's code erased meanwhile passed over, the
                // open values' test after each (package 1560); where graph_walk_code finds no read of them runs any,
                // core's walk
                graph_for_each(*views.open, p, ops, &ctx, [](void* c, const void* e) {
                    auto* x = static_cast<Ctx*>(c);
                    x->v->_cur = x->here;
                    x->v->_run(e, x->in, x->v->_path.at(x->end, x->i++));
                    x->v->views.open->check();   // back into the iteration: the container under the open values
                    return true;
                }, graph_walk_code(views, p, ops, _cur, false));
            }
            _cur = ctx.here;
        }

        SGCL_NOINLINE void GraphValidate::_record(const void* p, const ValueOps* ops, size_t end) {
            Frame& fr = _push(K_record, end);
            GraphOpen& open = *views.open;
            field_list fields;
            const MapperTable& t = graph_table(views, p, ops, _cur, fields);
            open.check();
            if (writes_value_form(t)) [[unlikely]] {
                // the value form's value, walked at the record's path
                const ValueOps* o = nullptr;
                const ViewLink* below = _cur;
                const void* v = graph_value_form(views, t, p, ops, o, below);
                _items.push_back(GraphItem{v, nullptr, o, nullptr, 0, 0, 0, _fails.size(), 0, 0, below});
                fr.n = 1;
                return;
            }
            for (const MapperEntry& f : t) {
                if (f.flags & NoGet) [[unlikely]] {
                    continue;   // a mapper's write-only entry: no value
                }
                const ValueOps* o = nullptr;
                open.check();   // every field: the record under the open values (DESIGN 1514)
                const void* v = graph_entry(views, t, f, p, o);
                open.check();
                const size_t from = _fails.size();
                _check(t, f, v, o);
                _items.push_back(GraphItem{v, nullptr, o, f.name.data(), f.name.size(), 0, 0, from, _fails.size() - from, 0, graph_below(views, _cur, t, f)});
            }
            fr.n = _items.size() - fr.m_items;
        }

        bool GraphValidate::_step(Frame& fr) {
            GraphOpen& open = *views.open;
            if (fr.kind == K_indexed) {
                for (;;) {
                    if (fr.elem) {
                        open.close(1);   // the element done: nothing reads it again
                        fr.elem = false;
                    }
                    open.check();   // the container's place: under the open values (DESIGN 1514)
                    // the count read again: the program's code may have changed it
                    // while no element was open
                    const size_t n = fr.ops->kind == ValueKind::fixed ? fr.ops->fixed_count : fr.ops->count(fr.p);
                    if (fr.i >= n) {
                        return false;
                    }
                    const size_t i = fr.i++;
                    const size_t end = _path.at(fr.end, i);
                    const ValueOps* eo = nullptr;
                    const void* e = fr.ops->element_of(fr.p, i, &eo);
                    _cur = fr.views;
                    if (graph_reread(eo)) {
                        // open while it is walked: the program's code there may move it
                        open.element(fr.p, fr.ops, i, e, n);
                        fr.elem = true;
                    }
                    if (_begin(e, eo, end)) {
                        return true;
                    }
                }
            }
            while (fr.i < fr.n) {
                open.check();   // the part's place: under the open values
                const GraphItem it = _items[fr.m_items + fr.i++];
                size_t end;
                switch (fr.kind) {
                    case K_record:
                        end = it.name ? _path.at(fr.end, std::string_view(it.name, it.name_len)) : fr.end;   // a value form: the record's path
                        for (size_t k = it.names; k < it.names + it.names_count; ++k) {
                            _fail(_fails[k].code, end, _fails[k].why);
                        }
                        break;
                    case K_kept:
                        end = fr.ops->kind == ValueKind::map ? _path.at(fr.end, std::string_view(_keys).substr(it.key, it.key_len))
                                                             : _path.at(fr.end, it.index);
                        _cur = fr.views;
                        if (_begin(it.a, it.ops, end)) {
                            return true;
                        }
                        continue;
                    default:
                        end = _path.at(fr.end, it.index);
                        break;
                }
                _cur = it.views;
                if (_begin(it.a, it.ops, end)) {
                    return true;
                }
            }
            return false;
        }

        SGCL_NOINLINE void GraphValidate::_check(const MapperTable& fields, const MapperEntry& f, const void* value, const ValueOps* ops) {
            if ((f.flags & Required) && (ops->kind == ValueKind::pointer || ops->kind == ValueKind::optional) && !ops->has_value(value)) {
                _fails.push_back(Fail{errc::missing_field, "missing field"});
            }
            if (const FieldConstraint* c = FieldAccess::constraint(fields, f)) {
                std::string why;
                bool ran = false;
                if (!constraint_holds(fields, *c, value, ops, why, ran)) {
                    _fails.push_back(Fail{errc::invalid_value, std::move(why)});
                }
                if (ran) [[unlikely]] {
                    // the check called the program's code: a type's own
                    // to_text, a count of a program's container (DESIGN 1543)
                    views.open->ran();
                }
            }
        }

        void GraphValidate::_fail(errc code, size_t end, const std::string& why) {
            error e(code, 0, string(why));
            ErrorAccess::without_place(e);
            e.set_path(_path.named(end, "error", errors.size()));
            errors.push_back(std::move(e));
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        void GraphDiff::_change(size_t end, const std::string& before, const std::string& after) {
            changes.push_back(field_change{_path.named(end, "change", changes.size()), string(before), string(after)});
        }
    }
}
