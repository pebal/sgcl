//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/consistent.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/consistent.h>
#include <src/hash/consistent_state.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace sgcl::inline v1::hash {
    rendezvous::rendezvous()
    : _s(make_tracked<detail::RendezvousState>()) {
    }

    void rendezvous::add(const string& node, double weight) {
        if (!(weight > 0) || !std::isfinite(weight)) {
            throw std::invalid_argument("sgcl::hash::rendezvous::add: a weight above 0");
        }
        auto& s = *_s;
        if (auto i = s.find(node)) {
            s.nodes[*i].weight = weight;
            return;
        }
        s.nodes.push_back({node, weight, detail::node_hash(node, 0)});
        s.index.emplace(node, uint32_t(s.nodes.size() - 1));
    }

    bool rendezvous::remove(string_view node) noexcept {
        auto& s = *_s;
        auto i = s.find(node);
        if (!i) {
            return false;
        }
        s.erase(*i);
        return true;
    }

    auto rendezvous::pick(string_view key) const noexcept -> optional<string> {
        const uint64_t k = detail::key_hash(key);
        const detail::RendezvousNode* best = nullptr;
        double top = 0;
        for (const auto& n : _s->nodes) {
            const double s = detail::rendezvous_score(k, n);
            if (!best || s > top) {
                best = &n;
                top = s;
            }
        }
        if (!best) {
            return nullopt;
        }
        return best->name;
    }

    auto rendezvous::pick(string_view key, size_t count) const -> vector<string> {
        const uint64_t k = detail::key_hash(key);
        std::vector<pair<double, size_t>> scores;
        scores.reserve(_s->nodes.size());
        for (size_t i = 0; i < _s->nodes.size(); ++i) {
            scores.push_back({detail::rendezvous_score(k, _s->nodes[i]), i});
        }
        count = std::min(count, scores.size());
        std::partial_sort(scores.begin(), scores.begin() + std::ptrdiff_t(count), scores.end(),
                          [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        vector<string> out;
        out.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            out.push_back(_s->nodes[scores[i].second].name);
        }
        return out;
    }

    size_t rendezvous::size() const noexcept {
        return _s->nodes.size();
    }

    bool rendezvous::empty() const noexcept {
        return _s->nodes.empty();
    }

    auto rendezvous::nodes() const -> vector<pair<string, double>> {
        vector<pair<string, double>> out;
        out.reserve(_s->nodes.size());
        for (const auto& n : _s->nodes) {
            out.push_back({n.name, n.weight});
        }
        return out;
    }

    rendezvous rendezvous::clone() const {
        rendezvous r;
        r._s->nodes = _s->nodes;
        r._s->index = _s->index;
        return r;
    }

    ring::ring(size_t replicas)
    : _s(make_tracked<detail::RingState>()) {
        if (replicas == 0 || replicas > detail::RingMaxPoints) {
            throw std::invalid_argument("sgcl::hash::ring: replicas above 0 and at most 16777216");
        }
        _s->replicas = replicas;
    }

    void ring::add(const string& node, unsigned weight) {
        if (weight == 0) {
            throw std::invalid_argument("sgcl::hash::ring::add: a weight above 0");
        }
        auto& s = *_s;
        const auto i = s.find(node);
        // the ring's points with this node at its new weight, checked
        // before anything changes (units stays below 2^24, so no sum wraps)
        const uint64_t units = s.units - (i ? s.nodes[*i].weight : 0) + weight;
        uint64_t points;
        if (!sgcl::detail::checked_mul(units, uint64_t(s.replicas), points) || points > detail::RingMaxPoints) {
            throw std::invalid_argument("sgcl::hash::ring::add: more than 16777216 points (replicas times the weights)");
        }
        if (i) {
            if (s.nodes[*i].weight == weight) {
                return;
            }
            s.drop_points(*i, false);
            s.nodes[*i].weight = weight;
            s.units = units;
            s.add_points(*i);
            return;
        }
        s.nodes.push_back({node, weight});
        s.index.emplace(node, uint32_t(s.nodes.size() - 1));
        s.units = units;
        s.add_points(uint32_t(s.nodes.size() - 1));
    }

    bool ring::remove(string_view node) noexcept {
        auto& s = *_s;
        const auto i = s.find(node);
        if (!i) {
            return false;
        }
        s.drop_points(*i, true);
        s.units -= s.nodes[*i].weight;
        s.index.erase(s.nodes[*i].name);
        s.nodes.erase(s.nodes.begin() + std::ptrdiff_t(*i));
        for (uint32_t j = *i; j < s.nodes.size(); ++j) {
            s.index.find(s.nodes[j].name)->second = j;
        }
        return true;
    }

    auto ring::pick(string_view key) const noexcept -> optional<string> {
        const auto& p = _s->points;
        if (p.empty()) {
            return nullopt;
        }
        return _s->nodes[p[_first(detail::key_hash(key))].node].name;
    }

    auto ring::pick(string_view key, size_t count) const -> vector<string> {
        const auto& p = _s->points;
        vector<string> out;
        count = std::min(count, _s->nodes.size());
        if (p.empty() || count == 0) {
            return out;
        }
        out.reserve(count);
        std::vector<bool> taken(_s->nodes.size(), false);
        size_t at = _first(detail::key_hash(key));
        for (size_t seen = 0; seen < p.size() && out.size() < count; ++seen, at = at + 1 == p.size() ? 0 : at + 1) {
            const uint32_t n = p[at].node;
            if (!taken[n]) {
                taken[n] = true;
                out.push_back(_s->nodes[n].name);
            }
        }
        return out;
    }

    size_t ring::size() const noexcept {
        return _s->nodes.size();
    }

    bool ring::empty() const noexcept {
        return _s->nodes.empty();
    }

    size_t ring::replicas() const noexcept {
        return _s->replicas;
    }

    auto ring::nodes() const -> vector<pair<string, unsigned>> {
        vector<pair<string, unsigned>> out;
        out.reserve(_s->nodes.size());
        for (const auto& n : _s->nodes) {
            out.push_back({n.name, n.weight});
        }
        return out;
    }

    ring ring::clone() const {
        ring r(_s->replicas);
        r._s->nodes = _s->nodes;
        r._s->points = _s->points;
        r._s->index = _s->index;
        r._s->units = _s->units;
        return r;
    }

    size_t ring::_first(uint64_t h) const noexcept {
        const auto& p = _s->points;
        auto it = std::lower_bound(p.begin(), p.end(), h, [](const detail::RingPoint& a, uint64_t v) { return a.point < v; });
        return it == p.end() ? 0 : size_t(it - p.begin());
    }
}
