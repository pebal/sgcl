//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Pairs of graphs that differ in many places, for the bounds of diff_fields
// (DESIGN 1657): what its result and its work are counted in, a path that
// begins at an earlier change written out, and the shapes.
#pragma once

#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/graph.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace diff_bound {
    using namespace sgcl;
    using namespace sgcl::encoding;

    struct inner {
        vector<int32_t> e;

        void describe(field_list& f) {
            f.add("e", e);
        }
    };

    struct node {
        vector<int32_t> ahead;   // numbers before the links
        int32_t v = 0;
        string s;
        tracked_ptr<node> next;
        vector<tracked_ptr<node>> l;
        map<string, tracked_ptr<node>> links;
        vector<int32_t> e;   // and after them
        map<string, int32_t> m;
        inner in;
        set<int32_t> of;

        void describe(field_list& f) {
            f.add("ahead", ahead);
            f.add("v", v).min(0);
            f.add("s", s);
            f.add("next", next);
            f.add("l", l);
            f.add("links", links);
            f.add("e", e);
            f.add("m", m);
            f.add("in", in);
            f.add("of", of);
        }
    };
    using ptr = tracked_ptr<node>;

    // The size of an object as diff_fields.md has it: one for itself, one a
    // field, an element and a key, one a character of a text or a key
    inline size_t size_of(const node& x) {
        size_t n = 1 + 10 + 1 + x.ahead.size() + x.s.size() + x.l.size() + x.e.size() + x.in.e.size() + x.of.size();   // (1: in's own field)
        for (const auto& [k, v] : x.links) {
            n += 2 + k.size();
        }
        for (const auto& [k, v] : x.m) {
            n += 2 + k.size();
        }
        return n;
    }

    struct graph {
        ptr root;
        vector<ptr> all;

        size_t size() const {
            size_t n = 0;
            for (const ptr& x : all) {
                n += size_of(*x);
            }
            return n;
        }
    };

    inline graph made(size_t n, int32_t v = 0) {
        graph g;
        for (size_t i = 0; i < n; ++i) {
            g.all.push_back(make_tracked<node>());
            g.all[i]->v = v;
        }
        g.root = g.all[0];
        return g;
    }

    enum class where { ahead, after, map, record, set };

    // Every object differs from the other's
    inline graph chain(size_t n, int32_t v) {
        const graph g = made(n, v);
        for (size_t i = 0; i + 1 < n; ++i) {
            g.all[i]->next = g.all[i + 1];
        }
        return g;
    }

    // Two random links an object
    inline graph apart(size_t n, bool second) {
        const graph g = made(n);
        std::mt19937 r(second ? 5 : 6);
        for (const ptr& x : g.all) {
            x->l.push_back(g.all[r() % n]);
            x->l.push_back(g.all[r() % n]);
        }
        for (const size_t i : {n - 1, n / 2, n / 3}) {
            g.all[i]->v = second;
        }
        return g;
    }

    inline graph ring(size_t n, int32_t last) {
        const graph g = made(n);
        for (size_t i = 0; i < n; ++i) {
            g.all[i]->next = g.all[(i + 1) % n];
        }
        g.all[n - 1]->v = last;
        return g;
    }

    inline void numbers(const ptr& x, size_t n, where at) {
        for (size_t i = 0; i < n; ++i) {
            const int32_t k = int32_t(i) + 1;
            switch (at) {
                case where::ahead:
                    x->ahead.push_back(k);
                    break;
                case where::after:
                    x->e.push_back(k);
                    break;
                case where::map:
                    x->m.insert_or_assign(string(std::to_string(i)), k);
                    break;
                case where::record:
                    x->in.e.push_back(k);
                    break;
                case where::set:
                    x->of.insert(k);
                    break;
            }
        }
    }

    // One object n times, with that many numbers or that long a text, or n
    // objects of their own numbers
    inline graph star(size_t n, bool many, size_t held, size_t text) {
        const graph g = made(many ? n + 1 : 2);
        for (size_t i = 0; i < n; ++i) {
            g.root->l.push_back(g.all[many ? i + 1 : 1]);
            if (many) {
                g.all[i + 1]->v = int32_t(i) + 1;
            }
        }
        if (!many) {
            numbers(g.all[1], held, where::after);
            g.all[1]->s = string(std::string(text, 'x'));
        }
        return g;
    }

    // h -> a -> h, h of n numbers: against a chain of 2n each pair of h with
    // another holds them all
    inline graph nest(size_t n, where at, unsigned link) {
        const graph g = made(2);
        for (size_t i = 0; i < 2; ++i) {
            const ptr to = g.all[1 - i];
            if (link == 0) {
                g.all[i]->next = to;
            } else if (link == 1) {
                g.all[i]->l.push_back(to);
            } else {
                g.all[i]->links.insert_or_assign(string("to"), to);
            }
        }
        numbers(g.root, n, at);
        return g;
    }

    inline graph links(size_t n, unsigned link) {
        const graph g = made(n);
        for (size_t i = 0; i + 1 < n; ++i) {
            const ptr to = g.all[i + 1];
            if (link == 0) {
                g.all[i]->next = to;
            } else if (link == 1) {
                g.all[i]->l.push_back(to);
            } else {
                g.all[i]->links.insert_or_assign(string("to"), to);
            }
        }
        return g;
    }

    inline std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // The path of each change whole: one that begins at an earlier change
    // put together from that one's, as field_change.md says
    inline std::vector<std::string> whole_paths(const std::vector<std::string>& given, std::string_view what = "change") {
        std::vector<std::string> out;
        for (const std::string& p : given) {
            const std::string head = "#(" + std::string(what) + " ";
            if (p.compare(0, head.size(), head) != 0) {
                out.push_back(p);
                continue;
            }
            const size_t end = p.find(")#");
            if (end == std::string::npos) {
                throw std::runtime_error("no end of a reference: " + p);
            }
            size_t index = 0, up = 0;
            const char* at = std::from_chars(p.data() + head.size(), p.data() + end, index).ptr;
            if (at != p.data() + end) {
                if (std::string_view(at, 2) != ", ") {
                    throw std::runtime_error("no reference: " + p);
                }
                at = std::from_chars(at + 2, p.data() + end, up).ptr;
                if (std::string_view(at, size_t(p.data() + end - at)) != " up" || !up) {
                    throw std::runtime_error("no reference: " + p);
                }
            }
            if (index >= out.size()) {
                throw std::runtime_error("no earlier one: " + p);
            }
            std::string whole = out[index];
            for (; up; --up) {
                const size_t slash = whole.rfind('/');
                if (slash == std::string::npos) {
                    throw std::runtime_error("more steps than the path has: " + p);
                }
                whole.resize(slash);
            }
            out.push_back(whole + p.substr(end + 2));
        }
        return out;
    }

    inline std::vector<std::string> paths_of(const vector<field_change>& d) {
        std::vector<std::string> out;
        for (const field_change& c : d) {
            out.push_back(text(c.path));
        }
        return out;
    }

    struct counts {
        size_t reads = 0;
        size_t changes = 0;
        size_t paths = 0;
        size_t texts = 0;
    };

    // What diff_fields of the two does, its work cut off far past the bound
    inline counts counts_of(const ptr& a, const ptr& b, size_t most) {
        static size_t reads, cap;
        reads = 0;
        cap = most;
        const mapper_view<node> view({{"ahead", &node::ahead},
                                      {"v", [](const node& x) {
                                           if (++reads > cap) {
                                               throw std::runtime_error("more objects read than the bound");
                                           }
                                           return x.v;
                                       }},
                                      {"s", &node::s},
                                      {"next", &node::next},
                                      {"l", &node::l},
                                      {"links", &node::links},
                                      {"e", &node::e},
                                      {"m", &node::m},
                                      {"in", &node::in},
                                      {"of", &node::of}});
        counts c;
        for (const field_change& d : diff_fields(a, b, view)) {
            ++c.changes;
            c.paths += d.path.size();
            c.texts += d.before.size() + d.after.size();
        }
        c.reads = reads;
        return c;
    }
}
