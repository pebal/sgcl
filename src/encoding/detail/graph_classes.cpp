//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/encoding/detail/graph_classes.h>

#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/encoding/detail/graph.h>   // graph_class_hash_bits

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // A hash as the classes keep it: its low bits, all of them but in
        // the tests that make hashes meet
        size_t graph_class_hash(size_t h) noexcept {
            return graph_class_hash_bits < 64 ? h & ((size_t(1) << graph_class_hash_bits) - 1) : h;
        }

        // The hash of a link's place p with t, the hash of the place it lies
        // in. Keyed: places that are known outside (a list's first elements)
        // are summed over a node's links
        size_t graph_place(size_t t, size_t p) noexcept {
            return KeyedHash::combine(t, p);
        }

        constexpr size_t PartHash = 15;   // the hash of a part that is a node
        constexpr size_t MostNumbers = size_t(UINT32_MAX) - 1;
    }

    bool GraphClasses::link(const void* object, uint32_t type, const ValueOps* ops) {
        if ((_objects + 1) * 4 > _cap * 3) {
            _grow();
        }
        uint32_t& slot = _slots[_slot(object, type)];
        const bool fresh = !slot;
        if (fresh) {
            slot = _add(object, 0, type) + 1;
            ++_objects;
            if (type >= _ops.size()) {
                _ops.resize(size_t(type) + 1);
            }
            _ops[type] = ops;
        }
        const uint32_t to = slot - 1;
        if (!fresh && _seconds != SIZE_MAX) {
            _seen_again(to);
        }
        _open.push_back(Link{0, to, 0});
        return fresh;
    }

    void GraphClasses::_grow() {
        _cap = _cap ? _cap * 2 : 64;
        _slots = std::make_unique<uint32_t[]>(_cap);
        for (size_t i = 0; i < _nodes.size(); ++i) {
            if (_nodes[i].object) {
                _slots[_slot(_nodes[i].object, _nodes[i].type)] = uint32_t(i) + 1;
            }
        }
    }

    uint32_t GraphClasses::_add(const void* object, size_t h, uint32_t type) {
        if (_nodes.size() >= MostNumbers) {
            throw std::length_error(std::string(_tool) + ": more than 2^32 - 2 objects");
        }
        _nodes.push_back(Node{object, h, type, 0, 0, _seconds != SIZE_MAX});
        return uint32_t(_nodes.size() - 1);
    }

    void GraphClasses::_take(uint32_t node) {
        const size_t from = _parts.back();
        if (_open.size() - from > MostNumbers - _links.size()) {
            throw std::length_error(std::string(_tool) + ": more than 2^32 - 2 pointers");
        }
        _nodes[node].links = uint32_t(_links.size());
        _nodes[node].count = uint32_t(_open.size() - from);
        for (size_t i = from; i < _open.size(); ++i) {
            _links.push_back(Link{graph_class_hash(_open[i].place), _open[i].to, node});
        }
        _open.resize(from);
    }

    size_t GraphClasses::_joined(size_t h) {
        const uint32_t node = _add(nullptr, graph_class_hash(h), None);
        _take(node);
        _open.push_back(Link{0, node, 0});
        return PartHash;
    }

    void GraphClasses::place(size_t t) {
        if (_open.size() > _parts.back()) {
            _open.back().place = graph_place(t, _open.back().place);
        }
    }

    uint32_t GraphClasses::value(size_t h) {
        const uint32_t node = _add(nullptr, graph_class_hash(h), None);
        _take(node);
        done();
        return node;
    }

    void GraphClasses::object(uint32_t node, size_t h) {
        _nodes[node].hash = graph_class_hash(h);
        _take(node);
        done();
    }

    void GraphClasses::second() noexcept {
        _seconds = _nodes.size();
    }

    void GraphClasses::_seen_again(uint32_t node) {
        // an object of the first value, read: it and all it leads to are the
        // second's too
        if (_nodes[node].second) {
            return;
        }
        _nodes[node].second = true;
        _again.push_back(node);
        while (!_again.empty()) {
            const Node n = _nodes[_again.back()];
            _again.pop_back();
            for (uint32_t i = 0; i < n.count; ++i) {
                Node& to = _nodes[_links[n.links + i].to];
                if (!to.second) {
                    to.second = true;
                    _again.push_back(_links[n.links + i].to);
                }
            }
        }
    }

    void GraphClasses::begin() {
        const size_t n = _nodes.size();
        // the links by the nodes they lead to
        _in_from.assign(n + 1, 0);
        for (const Link& l : _links) {
            ++_in_from[l.to];
        }
        uint32_t sum = 0;
        for (uint32_t& from : _in_from) {
            from = std::exchange(sum, sum + from);
        }
        _in.resize(_links.size());
        for (size_t i = 0; i < _links.size(); ++i) {
            _in[_in_from[_links[i].to]++] = uint32_t(i);
        }
        for (size_t i = n; i > 0; --i) {
            _in_from[i] = _in_from[i - 1];
        }
        _in_from[0] = 0;
        // the first classes
        _order.resize(n);
        for (size_t i = 0; i < n; ++i) {
            _order[i] = uint32_t(i);
        }
        auto before = [this](uint32_t x, uint32_t y) {
            const Node& a = _nodes[x];
            const Node& b = _nodes[y];
            return a.type != b.type ? a.type < b.type : a.hash < b.hash;
        };
        std::sort(_order.begin(), _order.end(), before);
        steps += n;
        _class.resize(n);
        _at.resize(n);
        _sum.assign(n, 0);
        for (size_t i = 0; i < n; ++i) {
            if (i == 0 || before(_order[i - 1], _order[i])) {
                _queue.push_back(uint32_t(_first.size()));
                _first.push_back(uint32_t(i));
                _size.push_back(0);
                _met.push_back(0);
                _second.push_back(0);
            }
            ++_size.back();
            _second.back() += _nodes[_order[i]].second;
            _class[_order[i]] = uint32_t(_first.size() - 1);
            _at[_order[i]] = uint32_t(i);
        }
        _run();
        _checking = true;
        _stale.assign(n, 1);
        _asked.resize(n);
        for (size_t i = 0; i < n; ++i) {
            _asked[i] = uint32_t(i);
        }
    }

    void GraphClasses::_ask(uint32_t node) {
        for (uint32_t i = _in_from[node]; i < _in_from[node + 1]; ++i) {
            // out of the values inside an object, each of which has one link
            // to it, up to the object
            uint32_t from = _links[_in[i]].from;
            ++steps;
            while (!_stale[from]) {
                _stale[from] = 1;
                _asked.push_back(from);
                if (_nodes[from].object || _in_from[from] == _in_from[from + 1]) {
                    break;
                }
                from = _links[_in[_in_from[from]]].from;
                ++steps;
            }
        }
    }

    std::vector<uint32_t> GraphClasses::asked() const {
        std::vector<uint32_t> r;
        for (const uint32_t node : _asked) {
            if (_nodes[node].object && _second[_class[node]]) {
                r.push_back(node);
            }
        }
        std::sort(r.begin(), r.end(), [this](uint32_t x, uint32_t y) { return _class[x] != _class[y] ? _class[x] < _class[y] : _at[x] < _at[y]; });
        return r;
    }

    uint32_t GraphClasses::compared(uint32_t c) const noexcept {
        for (uint32_t i = _first[c], end = i + _size[c]; i < end; ++i) {
            if (!_stale[_order[i]]) {
                return _order[i];
            }
        }
        return None;
    }

    void GraphClasses::part(const std::vector<Kind>& kinds) {
        for (const uint32_t node : _asked) {
            _stale[node] = 0;
        }
        _asked.clear();
        for (const Kind& k : kinds) {
            _touch(k.node);
            _sum[k.node] = k.kind;
        }
        _part_touched();
        _run();
    }

    void GraphClasses::_touch(uint32_t node) {
        const uint32_t c = _class[node];
        const uint32_t front = _first[c] + _met[c];
        if (_at[node] < front) {
            return;   // there already
        }
        if (_met[c]++ == 0) {
            _split.push_back(c);
        }
        const uint32_t other = _order[front];
        std::swap(_order[front], _order[_at[node]]);
        _at[other] = _at[node];
        _at[node] = front;
    }

    void GraphClasses::_run() {
        std::vector<uint32_t> by;
        while (!_queue.empty()) {
            const uint32_t s = _queue.back();
            _queue.pop_back();
            by.assign(_order.begin() + _first[s], _order.begin() + _first[s] + _size[s]);   // (s itself may part meanwhile)
            for (const uint32_t to : by) {
                const uint32_t end = _in_from[to + 1];
                for (uint32_t i = _in_from[to]; i < end; ++i) {
                    const Link& l = _links[_in[i]];
                    _touch(l.from);
                    _sum[l.from] += l.place;
                }
                steps += end - _in_from[to] + 1;
            }
            _part_touched();
        }
    }

    void GraphClasses::_part_touched() {
        for (const uint32_t c : _split) {
            _part(c);
        }
        _split.clear();
    }

    void GraphClasses::_part(uint32_t c) {
        const uint32_t from = _first[c], met = std::exchange(_met[c], 0), end = from + _size[c];
        uint32_t* const at = _order.data() + from;
        const size_t one = _sum[at[0]];
        if (!std::all_of(at, at + met, [&](uint32_t x) { return _sum[x] == one; })) {
            std::sort(at, at + met, [this](uint32_t x, uint32_t y) { return _sum[x] < _sum[y]; });
            for (uint32_t i = 0; i < met; ++i) {
                _at[at[i]] = from + i;
            }
        }
        steps += met;
        // the parts: the nodes met by what they sum to, then the others; the
        // largest stays the class
        uint32_t large = from + met, most = _size[c] - met;   // (none of them: most is 0)
        for (uint32_t i = from; i < from + met;) {
            uint32_t j = i;
            while (j < from + met && _sum[_order[j]] == _sum[_order[i]]) {
                ++j;
            }
            if (j - i > most) {
                large = i;
                most = j - i;
            }
            i = j;
        }
        for (uint32_t i = from; i < end;) {
            uint32_t j = i;
            if (i >= from + met) {
                j = end;
            } else {
                while (j < from + met && _sum[_order[j]] == _sum[_order[i]]) {
                    ++j;
                }
            }
            if (i != large) {
                const uint32_t part = uint32_t(_first.size());
                _first.push_back(i);
                _size.push_back(j - i);
                _met.push_back(0);
                _queue.push_back(part);
                uint32_t second = 0;
                for (uint32_t k = i; k < j; ++k) {
                    _class[_order[k]] = part;
                    second += _nodes[_order[k]].second;
                }
                _second.push_back(second);
                _second[c] -= second;
                for (uint32_t k = i; k < j && _checking; ++k) {
                    if (_nodes[_order[k]].object) {
                        _ask(_order[k]);
                    }
                }
            }
            i = j;
        }
        _first[c] = large;
        _size[c] = most;
        for (uint32_t i = from; i < from + met; ++i) {
            _sum[_order[i]] = 0;
        }
    }

    void GraphClasses::settle() {
        // the numbers of the classes are all that is asked from now on
        for (auto* v : {&_order, &_at, &_first, &_size, &_met, &_in, &_in_from, &_queue, &_split, &_again, &_second, &_asked}) {
            std::vector<uint32_t>().swap(*v);
        }
        std::vector<size_t>().swap(_sum);
        std::vector<uint8_t>().swap(_stale);
        std::vector<Link>().swap(_links);
        std::vector<Link>().swap(_open);
    }
}
