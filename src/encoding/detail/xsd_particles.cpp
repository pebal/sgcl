//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The content models' tables, and the constraints on them a schema must
// meet (Part 1, 3.8.6 and 3.9.6): Unique Particle Attribution and Element
// Declarations Consistent.
//
// A particle's tables: whether it can match nothing (nullable), and for a
// group the elements and wildcards each child can start with, by name and
// child position, so that the matcher (xsd_validate.cpp) finds the child an
// element enters in a binary search. Repetitions stay counters: maxOccurs
// is a bound the matcher compares, never a copy of the particle.
//
// Unique Particle Attribution on that form: two particles compete for an
// element when both can take it in one state of the matcher. The states are
// told apart by what each particle allows once it may also be left (Tail:
// a repetition that can go on, the optional rest of a sequence): within a
// group, the children one start can reach (a choice's, a sequence's run up
// to its first required child), a child's Tail against the siblings after
// it, and a child's Tail against the group's own restart. Particles are
// told apart by their place (leaf and child position), so that a group used
// twice is two particles.
//
// The work is the sizes of those sets, which nested optional groups make
// grow faster than the schema: every set made is charged to the compile's
// budget (WorkBudget, proportional to the schema's bytes), and a schema
// past it is refused, never compiled for minutes.
#include <src/encoding/detail/xsd_model.h>

#include <sgcl/core/detail/work_budget.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        constexpr uint32_t MaxModelDepth = 256;

        // An element or wildcard a particle may start with (or go on with)
        struct Entry {
            int32_t name;   // a name id; -1 for a wildcard
            int32_t leaf;   // the particle that takes it
            int32_t pos;    // the child position at the particle the set is of (-1 at a leaf)
            int32_t wildcard;
        };

        using Set = std::vector<Entry>;

        bool overlap(const XsdWildcard& a, const XsdWildcard& b) {
            using K = XsdWildcard::Kind;
            if (a.kind == K::any || b.kind == K::any) return true;
            if (a.kind == K::other && b.kind == K::other) return true;   // both allow any third namespace
            if (a.kind == K::list && b.kind == K::list) {
                for (auto& n : a.namespaces) {
                    if (b.allows(n)) return true;
                }
                return false;
            }
            const XsdWildcard& l = a.kind == K::list ? a : b;
            const XsdWildcard& o = a.kind == K::list ? b : a;
            for (auto& n : l.namespaces) {
                if (o.allows(n)) return true;
            }
            return false;
        }

        class Builder {
        public:
            Builder(XsdSchema& s, sgcl::detail::WorkBudget& budget, size_t max_entries)
            : _s(s), _budget(budget), _entries(max_entries) {
            }

            std::string run() {
                size_t n = _s.particles.size();
                _first.resize(n);
                _tail.resize(n);
                _decls.resize(n);
                std::vector<int32_t> order;
                if (auto e = _order(order); !e.empty()) return e;
                for (int32_t p : order) {
                    if (auto e = _build(p); !e.empty()) return e;
                    if (_budget.exhausted()) return _too_large();
                }
                if (auto e = _all_placement(); !e.empty()) return e;
                return {};
            }

        private:
            XsdSchema& _s;
            sgcl::detail::WorkBudget& _budget;
            size_t _entries;   // what the sets may still hold, all together (their memory)
            std::vector<Set> _first;
            std::vector<Set> _tail;
            std::vector<std::vector<std::pair<int32_t, int32_t>>> _decls;   // (name id, type) of every element inside

            std::string _too_large() const {
                return _over ? "the schema's content models are too large to compile (their tables' memory, twice the schema's bytes)"
                             : "the schema's content models are too large to compile (their work budget)";
            }

            std::string _name(int32_t p) const {
                const XsdParticle& q = _s.particles[size_t(p)];
                if (!q.group.empty()) return "the model group " + q.group.str();
                if (q.kind == XsdParticle::Kind::element) return "the element " + _s.elements[size_t(q.element)].name.key();
                return "a content model";
            }

            std::string _label(const Entry& e) const {
                if (e.name >= 0) return _s.name_list[size_t(e.name)].key();
                return "a wildcard (" + _s.wildcards[size_t(e.wildcard)].describe() + ")";
            }

            // Children before parents; a group inside itself refused; the
            // nesting bounded (the matcher keeps a frame a level)
            std::string _order(std::vector<int32_t>& out) {
                size_t n = _s.particles.size();
                std::vector<uint8_t> state(n, 0);
                std::vector<uint32_t> height(n, 1);
                for (size_t root = 0; root < n; ++root) {
                    if (state[root]) continue;
                    std::vector<std::pair<int32_t, size_t>> stack{{int32_t(root), 0}};
                    state[root] = 1;
                    while (!stack.empty()) {
                        auto& [p, next] = stack.back();
                        const XsdParticle& q = _s.particles[size_t(p)];
                        if (next < q.children.size()) {
                            int32_t c = q.children[next++];
                            if (state[size_t(c)] == 1) return _name(c) + " contains itself";
                            if (state[size_t(c)] == 0) {
                                state[size_t(c)] = 1;
                                stack.emplace_back(c, 0);
                            }
                            continue;
                        }
                        uint32_t h = 1;
                        for (int32_t c : q.children) h = std::max(h, height[size_t(c)] + 1);
                        if (h > MaxModelDepth) return "content models nested deeper than " + std::to_string(MaxModelDepth) + " particles";
                        height[size_t(p)] = h;
                        state[size_t(p)] = 2;
                        out.push_back(p);
                        stack.pop_back();
                    }
                }
                return {};
            }

            // n steps of work
            bool _work(size_t n) {
                return _budget.spend(n + 1);
            }

            // n entries made: memory while the sets live, and work
            bool _spend(size_t n) {
                if (n > _entries) {
                    _entries = 0;
                    _over = true;
                    return false;
                }
                _entries -= n;
                return _budget.spend(n + 1);
            }

            bool _over = false;

            std::string _build(int32_t p) {
                XsdParticle& q = _s.particles[size_t(p)];
                Set& first = _first[size_t(p)];
                Set& tail = _tail[size_t(p)];
                auto& decls = _decls[size_t(p)];
                bool repeats = q.max > std::max<uint64_t>(q.min, 1);   // may go on where it may also stop
                switch (q.kind) {
                    case XsdParticle::Kind::element: {
                        const XsdElement& e = _s.elements[size_t(q.element)];
                        q.names.clear();
                        if (!e.abstract) q.names.emplace_back(e.name_id, q.element);
                        for (int32_t m : e.substitutes) q.names.emplace_back(_s.elements[size_t(m)].name_id, m);
                        if (!_spend(3 * q.names.size() + 1)) return _too_large();   // the names, the first set, the declarations
                        std::sort(q.names.begin(), q.names.end());
                        q.names.erase(std::unique(q.names.begin(), q.names.end()), q.names.end());
                        for (size_t i = 1; i < q.names.size(); ++i) {
                            if (q.names[i].first == q.names[i - 1].first) return "two elements named " + _s.name_list[size_t(q.names[i].first)].key() + " stand for " + _name(p);
                        }
                        q.term_nullable = false;
                        decls.emplace_back(e.name_id, e.type);
                        for (int32_t m : e.substitutes) decls.emplace_back(_s.elements[size_t(m)].name_id, _s.elements[size_t(m)].type);
                        if (q.max > 0) {
                            for (auto& [name, decl] : q.names) first.push_back(Entry{name, p, -1, -1});
                        }
                        break;
                    }
                    case XsdParticle::Kind::any:
                        if (!_spend(2)) return _too_large();
                        q.term_nullable = false;
                        if (q.max > 0) first.push_back(Entry{-1, p, -1, q.wildcard});
                        break;
                    default:
                        if (auto e = _group(p); !e.empty()) return e;
                        break;
                }
                XsdParticle& r = _s.particles[size_t(p)];
                r.nullable = r.min == 0 || r.term_nullable || r.max == 0;
                if (r.kind == XsdParticle::Kind::element || r.kind == XsdParticle::Kind::any) {
                    if (repeats) tail = first;
                }
                (void)repeats;
                // Element Declarations Consistent: one name, one type
                std::sort(decls.begin(), decls.end());
                decls.erase(std::unique(decls.begin(), decls.end()), decls.end());
                for (size_t i = 1; i < decls.size(); ++i) {
                    if (decls[i].first == decls[i - 1].first) {
                        return "two declarations of " + _s.name_list[size_t(decls[i].first)].key() + " with different types in one content model";
                    }
                }
                return {};
            }

            std::string _group(int32_t p) {
                XsdParticle& q = _s.particles[size_t(p)];
                size_t n = q.children.size();
                using K = XsdParticle::Kind;
                // nullable term
                if (q.kind == K::choice) {
                    q.term_nullable = false;
                    for (int32_t c : q.children) q.term_nullable |= _s.particles[size_t(c)].nullable;
                } else {
                    q.term_nullable = true;
                    for (int32_t c : q.children) q.term_nullable &= _s.particles[size_t(c)].nullable;
                }
                if (q.kind == K::sequence) {
                    q.next_required.assign(n + 1, uint32_t(n));
                    for (size_t j = n; j-- > 0;) {
                        q.next_required[j] = _s.particles[size_t(q.children[j])].nullable ? q.next_required[j + 1] : uint32_t(j);
                    }
                }
                // the index: every child's first set by (name, position)
                q.names.clear();
                q.wildcards.clear();
                size_t total = 0;
                for (size_t j = 0; j < n; ++j) total += _first[size_t(q.children[j])].size();
                if (!_spend(2 * total)) return _too_large();   // the index, and the first set (at most as large)
                for (size_t j = 0; j < n; ++j) {
                    for (const Entry& e : _first[size_t(q.children[j])]) {
                        if (e.name >= 0) {
                            q.names.emplace_back(e.name, int32_t(j));
                        } else {
                            q.wildcards.emplace_back(e.wildcard, int32_t(j));
                        }
                    }
                }
                std::sort(q.names.begin(), q.names.end());
                q.names.erase(std::unique(q.names.begin(), q.names.end()), q.names.end());
                // the group's own first set: what one start reaches
                size_t reach = q.kind == K::sequence ? std::min<size_t>(q.next_required[0], n == 0 ? 0 : n - 1) : (n == 0 ? 0 : n - 1);
                Set& first = _first[size_t(p)];
                if (n > 0 && q.max > 0) {
                    for (size_t j = 0; j <= reach; ++j) {
                        for (const Entry& e : _first[size_t(q.children[j])]) first.push_back(Entry{e.name, e.leaf, int32_t(j), e.wildcard});
                    }
                }
                std::sort(first.begin(), first.end(), [](const Entry& a, const Entry& b) { return a.name < b.name || (a.name == b.name && a.leaf < b.leaf); });
                if (auto e = _unique_start(p); !e.empty()) return e;
                if (auto e = _follow(p); !e.empty()) return e;
                // what the declarations inside are
                auto& decls = _decls[size_t(p)];
                size_t dn = 0;
                for (int32_t c : q.children) dn += _decls[size_t(c)].size();
                if (!_spend(dn)) return _too_large();
                for (int32_t c : q.children) {
                    auto& cd = _decls[size_t(c)];
                    decls.insert(decls.end(), cd.begin(), cd.end());
                }
                return {};
            }

            bool _window(const XsdParticle& q, int32_t j1, int32_t j2) const {
                if (j1 == j2) return false;
                if (q.kind != XsdParticle::Kind::sequence) return true;
                int32_t lo = std::min(j1, j2), hi = std::max(j1, j2);
                return int32_t(q.next_required[size_t(lo)]) >= hi;
            }

            // Two children one start of the group reaches take one element
            std::string _unique_start(int32_t p) {
                const XsdParticle& q = _s.particles[size_t(p)];
                for (size_t i = 1; i < q.names.size(); ++i) {
                    if (q.names[i].first == q.names[i - 1].first && _window(q, q.names[i - 1].second, q.names[i].second)) {
                        return "Unique Particle Attribution: two particles of " + _name(p) + " take " + _s.name_list[size_t(q.names[i].first)].key();
                    }
                }
                if (q.wildcards.empty()) return {};
                if (!_work(q.wildcards.size() * (q.names.size() + q.wildcards.size()))) return _too_large();
                for (size_t a = 0; a < q.wildcards.size(); ++a) {
                    const XsdWildcard& w = _s.wildcards[size_t(q.wildcards[a].first)];
                    for (auto& [name, pos] : q.names) {
                        if (_window(q, pos, q.wildcards[a].second) && w.allows(_s.name_list[size_t(name)].ns)) {
                            return "Unique Particle Attribution: " + _s.name_list[size_t(name)].key() + " and a wildcard of " + _name(p) + " compete";
                        }
                    }
                    for (size_t b = a + 1; b < q.wildcards.size(); ++b) {
                        if (_window(q, q.wildcards[a].second, q.wildcards[b].second) && overlap(w, _s.wildcards[size_t(q.wildcards[b].first)])) {
                            return "Unique Particle Attribution: two wildcards of " + _name(p) + " compete";
                        }
                    }
                }
                return {};
            }

            // Whether an entry of a Tail meets one of the entries of the
            // index at positions [lo, hi] (other than the same particle)
            bool _meets_window(const XsdParticle& q, const Entry& t, int32_t lo, int32_t hi) {
                if (lo > hi) return false;
                if (t.name >= 0) {
                    auto it = std::lower_bound(q.names.begin(), q.names.end(), std::make_pair(t.name, lo));
                    if (it != q.names.end() && it->first == t.name && it->second <= hi) return true;
                    const std::string_view ns = _s.name_list[size_t(t.name)].ns;
                    for (auto& [w, pos] : q.wildcards) {
                        _budget.spend();
                        if (pos >= lo && pos <= hi && _s.wildcards[size_t(w)].allows(ns)) return true;
                    }
                    return false;
                }
                const XsdWildcard& tw = _s.wildcards[size_t(t.wildcard)];
                _budget.spend(q.names.size() + q.wildcards.size());
                for (auto& [name, pos] : q.names) {
                    if (pos >= lo && pos <= hi && tw.allows(_s.name_list[size_t(name)].ns)) return true;
                }
                for (auto& [w, pos] : q.wildcards) {
                    if (pos >= lo && pos <= hi && overlap(tw, _s.wildcards[size_t(w)])) return true;
                }
                return false;
            }

            // Whether an entry of a child's Tail (the child at `pos`) meets the
            // group's restart (its first set): Conflict another particle, Same
            // the same particle (the counts may then split two ways: the
            // group is marked, the matcher follows both), None neither
            enum class Meet : uint8_t {
                none,
                same,
                conflict
            };

            Meet _meets_restart(int32_t p, const Entry& t, int32_t pos) {
                const Set& first = _first[size_t(p)];
                Meet out = Meet::none;
                if (t.name >= 0) {
                    auto it = std::lower_bound(first.begin(), first.end(), t.name, [](const Entry& e, int32_t n) { return e.name < n; });
                    for (; it != first.end() && it->name == t.name; ++it) {
                        _budget.spend();
                        if (it->pos != pos || it->leaf != t.leaf) return Meet::conflict;
                        out = Meet::same;
                    }
                    const std::string_view ns = _s.name_list[size_t(t.name)].ns;
                    for (const Entry& e : first) {
                        if (e.name >= 0) break;   // wildcards sort first (name -1)
                        _budget.spend();
                        if (_s.wildcards[size_t(e.wildcard)].allows(ns)) return Meet::conflict;
                    }
                    return out;
                }
                const XsdWildcard& tw = _s.wildcards[size_t(t.wildcard)];
                _budget.spend(first.size());
                for (const Entry& e : first) {
                    if (e.name >= 0) {
                        if (tw.allows(_s.name_list[size_t(e.name)].ns)) return Meet::conflict;
                    } else if (e.pos == pos && e.leaf == t.leaf) {
                        out = Meet::same;
                    } else if (overlap(tw, _s.wildcards[size_t(e.wildcard)])) {
                        return Meet::conflict;
                    }
                }
                return out;
            }

            // Tails: what a particle may go on with in a state where it may
            // also be left; the competitions they open inside the group
            std::string _follow(int32_t p) {
                const XsdParticle& q = _s.particles[size_t(p)];
                using K = XsdParticle::Kind;
                int32_t n = int32_t(q.children.size());
                bool restart = q.max > 1;                                   // the group may begin again
                bool repeats = q.max > std::max<uint64_t>(q.min, 1) || (q.term_nullable && q.max > 1);
                Set& tail = _tail[size_t(p)];
                bool splits = false;
                auto conflict = [&](const Entry& e) {
                    return "Unique Particle Attribution: " + _label(e) + " may continue a particle of " + _name(p) + " or start another";
                };
                if (q.kind == K::sequence) {
                    // the first position from which every child is nullable
                    int32_t z = n;
                    while (z > 0 && _s.particles[size_t(q.children[size_t(z - 1)])].nullable) --z;
                    for (int32_t j = 0; j < n; ++j) {
                        const Set& ct = _tail[size_t(q.children[size_t(j)])];
                        int32_t hi = j + 1 < n ? int32_t(q.next_required[size_t(j + 1)]) : n;
                        bool complete = hi >= n;   // every child after j nullable
                        if (!_spend(ct.size())) return _too_large();
                        for (const Entry& t : ct) {
                            if (_budget.exhausted()) return _too_large();
                            if (_meets_window(q, t, j + 1, std::min(hi, n - 1))) return conflict(t);
                            if (complete && restart) {
                                Meet m = _meets_restart(p, t, j);
                                if (m == Meet::conflict) return conflict(t);
                                if (m == Meet::same) splits = true;
                            }
                        }
                        if (complete && j + 1 >= z) {
                            for (const Entry& t : ct) tail.push_back(Entry{t.name, t.leaf, j, t.wildcard});
                        }
                    }
                    // the optional rest against the restart
                    if (restart && n > 0) {
                        int32_t from = std::max(z, 1);
                        int32_t reach = int32_t(std::min<uint32_t>(q.next_required[0], uint32_t(n - 1)));
                        for (int32_t j = from; j < n; ++j) {
                            const Set& cf = _first[size_t(q.children[size_t(j)])];
                            if (!_work(cf.size())) return _too_large();
                            for (const Entry& e : cf) {
                                if (_budget.exhausted()) return _too_large();
                                Entry t{e.name, e.leaf, j, e.wildcard};
                                if (_meets_window(q, t, 0, std::min(reach, j - 1)) || (reach > j && _meets_window(q, t, j + 1, reach))) return conflict(t);
                            }
                            // the restart reaches this child too: going on to it
                            // and beginning again take the same particle
                            if (j <= reach && !cf.empty()) splits = true;
                        }
                    }
                    for (int32_t j = std::max(z, 1); j < n; ++j) {
                        if (!_spend(_first[size_t(q.children[size_t(j)])].size())) return _too_large();
                        for (const Entry& e : _first[size_t(q.children[size_t(j)])]) tail.push_back(Entry{e.name, e.leaf, j, e.wildcard});
                    }
                } else if (q.kind == K::choice) {
                    for (int32_t j = 0; j < n; ++j) {
                        const Set& ct = _tail[size_t(q.children[size_t(j)])];
                        if (!_spend(ct.size())) return _too_large();
                        for (const Entry& t : ct) {
                            if (_budget.exhausted()) return _too_large();
                            if (restart) {
                                Meet m = _meets_restart(p, t, j);
                                if (m == Meet::conflict) return conflict(t);
                                if (m == Meet::same) splits = true;
                            }
                            tail.push_back(Entry{t.name, t.leaf, j, t.wildcard});
                        }
                    }
                } else {
                    for (int32_t j = 0; j < n; ++j) {
                        if (!_s.particles[size_t(q.children[size_t(j)])].nullable) continue;
                        if (!_spend(_first[size_t(q.children[size_t(j)])].size())) return _too_large();
                        for (const Entry& e : _first[size_t(q.children[size_t(j)])]) tail.push_back(Entry{e.name, e.leaf, j, e.wildcard});
                    }
                }
                if (repeats) {
                    if (!_spend(_first[size_t(p)].size())) return _too_large();
                    for (const Entry& e : _first[size_t(p)]) tail.push_back(e);
                }
                _s.particles[size_t(p)].splits = splits;
                // at the parent the positions are its own: the entries are re-tagged there
                for (Entry& e : tail) e.pos = -1;
                std::sort(tail.begin(), tail.end(), [](const Entry& a, const Entry& b) { return a.name < b.name || (a.name == b.name && a.leaf < b.leaf); });
                tail.erase(std::unique(tail.begin(), tail.end(), [](const Entry& a, const Entry& b) { return a.name == b.name && a.leaf == b.leaf && a.wildcard == b.wildcard; }), tail.end());
                return {};
            }

            // xs:all only at the top of a content model: a type's particle, or
            // a named group's whose reference is a type's particle
            std::string _all_placement() {
                std::vector<uint8_t> top(_s.particles.size(), 0);
                for (auto& t : _s.types) {
                    if (!t.simple && t.particle >= 0) top[size_t(t.particle)] = 1;
                }
                for (size_t p = 0; p < _s.particles.size(); ++p) {
                    const XsdParticle& q = _s.particles[p];
                    bool wrapper = q.kind == XsdParticle::Kind::sequence && q.group.empty() && q.children.size() == 1 && q.max <= 1;
                    for (int32_t c : q.children) {
                        if (_s.particles[size_t(c)].kind == XsdParticle::Kind::all && !(top[p] && wrapper)) {
                            return "xs:all inside another model group (it is allowed at the top of a content model only)";
                        }
                    }
                }
                return {};
            }
        };
    }

    std::string xsd_build_tables(XsdSchema& s, sgcl::detail::WorkBudget& budget, size_t max_entries) {
        Builder b(s, budget, max_entries);
        return b.run();
    }
}
