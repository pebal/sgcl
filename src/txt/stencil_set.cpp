//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/stencil_set.h (DESIGN 614)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/html_stencil.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>
#include <src/txt/stencil_state.h>
#include <src/txt/html_stencil_link.h>
#include <sgcl/core/detail/keyed_hash.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        // A name a render takes: a file (its main template) or a define of
        // a shared file; the routine of its program the render begins with,
        // or why it cannot be rendered (a call the file's reach leaves to a
        // name only other pages define)
        struct StencilSetEntry {
            string name;
            uint32_t file = 0;
            uint32_t routine = 0;
            bool broken = false;
            stencil_error error = stencil_error(0, 1, 1, "");
        };

        // A template of a file entered in a context: the routine of the
        // file's program that is its copy (html; a stencil's routine is its
        // own copy, context 0)
        struct StencilSetCopy {
            uint32_t origin = 0;
            uint32_t ctx = 0;
            uint32_t copy = 0;

            friend bool operator<(const StencilSetCopy& a, const StencilSetCopy& b) noexcept {
                return a.origin != b.origin ? a.origin < b.origin : a.ctx < b.ctx;
            }
        };

        struct StencilSetState {
            vector<stencil> files;
            vector<StencilSetEntry> entries;   // sorted by name
            // per file: the names it defines (the set's numbers) and their
            // routines of the parse, sorted by the number: what a render of
            // it looks up first
            vector<vector<std::pair<uint32_t, uint32_t>>> defines;   // managed, as the state (DESIGN 886)
            // per file: its copies by routine of the parse and context
            vector<vector<StencilSetCopy>> copies;   // managed, as the state
            size_t steps = 0;                        // every file's program's, the bound of a render's call room
            bool html = false;
        };

        namespace {
            // The render's entry, which a call's name is looked up in first
            struct SetWalk {
                const StencilSetState* set;
                uint32_t entry_file;
            };

            bool set_resolve(const void* self, const StencilState& st, uint32_t k, const StencilState*& to,
                             uint32_t& routine) noexcept {
                const SetWalk& w = *static_cast<const SetWalk*>(self);
                const StencilCall& c = st.links->calls[k];
                const auto& defs = w.set->defines[w.entry_file];
                auto d = std::lower_bound(defs.begin(), defs.end(), std::pair<uint32_t, uint32_t>(c.name_id, 0));
                if (d != defs.end() && d->first == c.name_id) {
                    const auto& copies = w.set->copies[w.entry_file];
                    StencilSetCopy key{d->second, c.ctx, 0};
                    auto i = std::lower_bound(copies.begin(), copies.end(), key);
                    if (i != copies.end() && i->origin == d->second && i->ctx == c.ctx) {
                        to = &StencilSetAccess::state(w.set->files[w.entry_file]);
                        routine = i->copy;
                        return true;
                    }
                }
                if (c.target == NoRoutine) {
                    return false;
                }
                to = &StencilSetAccess::state(w.set->files[c.file]);
                routine = c.target;
                return true;
            }

            stencil_error error_in(std::string_view text, size_t offset, const char* why, const string& file) {
                size_t line = 1, column = 1;
                for (size_t i = 0; i < offset && i < text.size(); ++i) {
                    if (text[i] == '\n') {
                        ++line;
                        column = 1;
                    } else {
                        ++column;
                    }
                }
                return stencil_error(offset, line, column, why, file);
            }

            std::string_view base_name(std::string_view name) noexcept {
                size_t slash = name.rfind('/');
                return slash == std::string_view::npos ? name : name.substr(slash + 1);
            }

            // What a parse of a set links: the names' numbers, the shared
            // table, every call's fallback; the entries
            struct SetLinker {
                StencilSetState& set;
                const vector<string>& names;          // the files' names
                // the set's numbers of the names: chosen by the files, so
                // under the keyed hash (DESIGN 548 g; a std::hash of crafted
                // names shares a bucket and the linking goes quadratic)
                std::unordered_map<std::string, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> ids;
                // by a name's number: the file and routine it stands for
                // without a define of the entry's (a file, a shared define;
                // NoRoutine in the file: none), and whether anything
                // defines it (a define anywhere, or a file)
                static constexpr uint32_t NoFile = ~uint32_t(0);
                std::vector<std::pair<uint32_t, uint32_t>> global;
                std::vector<bool> defined;

                uint32_t id_of(std::string_view name) {
                    auto i = ids.find(name);
                    if (i != ids.end()) {
                        return i->second;
                    }
                    const uint32_t id = uint32_t(ids.size());
                    ids.emplace(std::string(name), id);
                    global.push_back({NoFile, 0});
                    defined.push_back(false);
                    return id;
                }

                StencilState& state(size_t f) {
                    return StencilSetAccess::state(set.files[f]);
                }

                optional<stencil_error> link() {
                    const size_t n = set.files.size();
                    set.defines.resize(n);
                    // the managed lists at their size (DESIGN 946): a file's
                    // defines, and the entries, a file each and the defines
                    // of the shared files
                    size_t entries = n;
                    for (size_t f = 0; f < n; ++f) {
                        if (base_name(names[f].as_string_view()).substr(0, 1) == "_") {
                            entries += state(f).links->routines.size() - 1;
                        }
                    }
                    set.entries.reserve(entries);
                    for (size_t f = 0; f < n; ++f) {
                        uint32_t id = id_of(names[f].as_string_view());
                        global[id] = {uint32_t(f), 0};
                        defined[id] = true;
                    }
                    for (size_t f = 0; f < n; ++f) {
                        const StencilLinks& links = *state(f).links;
                        const bool shared = base_name(names[f].as_string_view()).substr(0, 1) == "_";
                        set.defines[f].reserve(links.routines.size() - 1);
                        for (size_t k = 1; k < links.routines.size(); ++k) {
                            const StencilRoutine& r = links.routines[k];
                            uint32_t id = id_of(links.name_of(r));
                            set.defines[f].push_back({id, uint32_t(k)});
                            defined[id] = true;
                            if (shared) {
                                if (global[id].first != NoFile) {
                                    return error_in(state(f).source.as_string_view(), r.at,
                                                    "a name of the set a shared file defines again", names[f]);
                                }
                                global[id] = {uint32_t(f), uint32_t(k)};
                                StencilSetEntry e;
                                e.name = string(links.name_of(r));
                                e.file = uint32_t(f);
                                e.routine = uint32_t(k);
                                set.entries.push_back(e);
                            }
                        }
                        std::sort(set.defines[f].begin(), set.defines[f].end());
                        StencilSetEntry e;
                        e.name = names[f];
                        e.file = uint32_t(f);
                        e.routine = 0;
                        set.entries.push_back(e);
                    }
                    std::sort(set.entries.begin(), set.entries.end(),
                              [](const StencilSetEntry& a, const StencilSetEntry& b) { return a.name < b.name; });
                    // every call's fallback: the file's own define (linked
                    // by its parse), else the set's name
                    for (size_t f = 0; f < n; ++f) {
                        StencilLinks& links = *state(f).links;
                        for (StencilCall& c : links.calls) {
                            c.name_id = id_of(links.name_of(c));
                            if (c.target != NoRoutine) {
                                c.file = uint32_t(f);
                                continue;
                            }
                            const auto g = global[c.name_id];
                            if (g.first != NoFile) {
                                c.file = g.first;
                                c.target = g.second;
                            } else if (!defined[c.name_id]) {
                                return error_in(state(f).source.as_string_view(), c.at, "no template of that name in the set",
                                                names[f]);
                            }
                        }
                    }
                    return nullopt;
                }

                // The template of a call of file f under the entry's file fe:
                // the entry's define, else the fallback; false: neither
                bool resolve(uint32_t fe, const StencilCall& c, uint32_t& file, uint32_t& routine) const {
                    const auto& defs = set.defines[fe];
                    auto d = std::lower_bound(defs.begin(), defs.end(), std::pair<uint32_t, uint32_t>(c.name_id, 0));
                    if (d != defs.end() && d->first == c.name_id) {
                        file = fe;
                        routine = d->second;
                        return true;
                    }
                    if (c.target == NoRoutine) {
                        return false;
                    }
                    file = c.file;
                    routine = c.target;
                    return true;
                }

                // The walks of a parse. The entries of one file resolve every
                // call alike (resolve: the entry's file decides), so the
                // reach is walked once per entry file, all its entries as
                // roots, and an entry cannot be rendered when its root
                // reaches a call no template answers: found by one walk back
                // from those calls. Each walk is linear in what it reaches;
                // the walks of all files together are bounded (a template
                // reached and a call followed count one each, DESIGN 548 c):
                // pages that each reach a long shared chain are a walk of
                // the chain a page.
                static constexpr uint64_t WalkBudget = uint64_t(1) << 24;
                uint64_t walked = 0;
                std::vector<std::vector<uint32_t>> mark;              // per file and routine: 1 + its number in the walk
                std::vector<std::pair<uint32_t, uint32_t>> nodes;     // the walk's: file and routine
                std::vector<std::pair<uint32_t, uint32_t>> edges;     // the calls followed: from, to
                struct Unresolved {
                    uint32_t node, file, at;
                };
                std::vector<Unresolved> unresolved;
                std::vector<uint32_t> work;

                uint32_t visit(uint32_t f, uint32_t r) {
                    if (mark[f].size() <= r) {
                        mark[f].resize(std::max<size_t>(r + 1, 2 * mark[f].size()), 0);
                    }
                    uint32_t& m = mark[f][r];
                    if (m == 0) {
                        nodes.push_back({f, r});
                        m = uint32_t(nodes.size());
                        work.push_back(m - 1);
                        ++walked;
                    }
                    return m - 1;
                }

                // The entries of the set by their file: [first, last) of one
                // file at a time
                std::vector<uint32_t> entries_by_file() const {
                    std::vector<uint32_t> order(set.entries.size());
                    for (size_t i = 0; i < order.size(); ++i) {
                        order[i] = uint32_t(i);
                    }
                    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
                        return set.entries[a].file < set.entries[b].file;
                    });
                    return order;
                }

                // One file's walk: root(entry, routine) gives an entry's
                // first routine; calls(f, r, follow) calls follow(ok, file,
                // routine, at) for each call of routine r of file f
                template<class Root, class Calls>
                optional<stencil_error> walk_file(const uint32_t* group, size_t count, Root root, Calls calls) {
                    const uint32_t fe = set.entries[group[0]].file;
                    nodes.clear();
                    edges.clear();
                    unresolved.clear();
                    work.clear();
                    std::vector<uint32_t> roots(count);
                    for (size_t i = 0; i < count; ++i) {
                        uint32_t r = 0;
                        if (auto x = root(set.entries[group[i]], r)) {
                            return x;
                        }
                        roots[i] = visit(fe, r);
                    }
                    while (!work.empty()) {
                        const uint32_t n = work.back();
                        work.pop_back();
                        const auto [f, r] = nodes[n];
                        auto follow = [&](bool ok, uint32_t tf, uint32_t tr, uint32_t at) {
                            if (!ok) {
                                unresolved.push_back({n, f, at});
                                return;
                            }
                            const uint32_t to = visit(tf, tr);
                            edges.push_back({n, to});
                            ++walked;
                        };
                        if (auto x = calls(f, r, follow)) {
                            return x;
                        }
                        if (walked > WalkBudget) {
                            return error_in(state(fe).source.as_string_view(), 0, "the templates the files of the set reach "
                                            "pass 2^24, counted over every file", names[fe]);
                        }
                    }
                    if (!unresolved.empty()) {
                        // back from the unresolved calls: every node that
                        // reaches one, with the call it reaches
                        constexpr uint32_t None = ~uint32_t(0);
                        std::vector<uint32_t> first(nodes.size() + 1, 0);
                        for (const auto& e : edges) {
                            ++first[e.second + 1];
                        }
                        for (size_t k = 1; k < first.size(); ++k) {
                            first[k] += first[k - 1];
                        }
                        std::vector<uint32_t> from(edges.size());
                        std::vector<uint32_t> fill(first.begin(), first.end() - 1);
                        for (const auto& e : edges) {
                            from[fill[e.second]++] = e.first;
                        }
                        std::vector<uint32_t> why(nodes.size(), None);
                        std::vector<uint32_t> queue;
                        for (size_t u = 0; u < unresolved.size(); ++u) {
                            if (why[unresolved[u].node] == None) {
                                why[unresolved[u].node] = uint32_t(u);
                                queue.push_back(unresolved[u].node);
                            }
                        }
                        for (size_t q = 0; q < queue.size(); ++q) {
                            const uint32_t n = queue[q];
                            for (uint32_t k = first[n]; k < first[n + 1]; ++k) {
                                if (why[from[k]] == None) {
                                    why[from[k]] = why[n];
                                    queue.push_back(from[k]);
                                }
                            }
                        }
                        for (size_t i = 0; i < count; ++i) {
                            if (why[roots[i]] != None) {
                                const Unresolved& u = unresolved[why[roots[i]]];
                                StencilSetEntry& e = set.entries[group[i]];
                                e.broken = true;
                                e.error = error_in(state(u.file).source.as_string_view(), u.at,
                                                   "no template of that name for the file rendered", names[u.file]);
                            }
                        }
                    }
                    for (const auto& [f, r] : nodes) {
                        mark[f][r] = 0;
                    }
                    return nullopt;
                }

                // Every file's walk
                template<class Root, class Calls>
                optional<stencil_error> walk_files(Root root, Calls calls) {
                    mark.resize(set.files.size());
                    const std::vector<uint32_t> order = entries_by_file();
                    for (size_t i = 0; i < order.size();) {
                        size_t j = i + 1;
                        while (j < order.size() && set.entries[order[j]].file == set.entries[order[i]].file) {
                            ++j;
                        }
                        if (auto x = walk_file(order.data() + i, j - i, root, calls)) {
                            return x;
                        }
                        i = j;
                    }
                    return nullopt;
                }

                // A stencil's set: each routine its own copy; an entry whose
                // reach meets a name it cannot resolve cannot be rendered
                optional<stencil_error> plain_entries() {
                    // per file, the calls of each routine: one pass over its
                    // steps (begin of routine k at call_first[f][k])
                    std::vector<std::vector<uint32_t>> call_first(set.files.size());
                    std::vector<std::vector<uint32_t>> call_list(set.files.size());
                    set.copies.reserve(set.files.size());
                    for (size_t f = 0; f < set.files.size(); ++f) {
                        const StencilState& st = state(f);
                        const StencilLinks& links = *st.links;
                        set.copies.emplace_back();
                        set.copies.back().reserve(links.routines.size());
                        for (size_t k = 0; k < links.routines.size(); ++k) {
                            set.copies.back().push_back({uint32_t(k), 0, uint32_t(k)});
                            const StencilRoutine& rt = links.routines[k];
                            call_first[f].push_back(uint32_t(call_list[f].size()));
                            for (size_t pc = rt.begin; pc < size_t(rt.begin) + rt.size; ++pc) {
                                if (st.steps()[pc].op == StencilOp::call) {
                                    call_list[f].push_back(st.steps()[pc].b);
                                }
                            }
                        }
                        call_first[f].push_back(uint32_t(call_list[f].size()));
                    }
                    uint32_t fe = 0;
                    auto root = [&](const StencilSetEntry& e, uint32_t& r) -> optional<stencil_error> {
                        fe = e.file;
                        r = e.routine;
                        return nullopt;
                    };
                    auto calls = [&](uint32_t f, uint32_t r, auto& follow) -> optional<stencil_error> {
                        const StencilLinks& links = *state(f).links;
                        for (uint32_t k = call_first[f][r]; k < call_first[f][r + 1]; ++k) {
                            const StencilCall& c = links.calls[call_list[f][k]];
                            uint32_t tf = 0, tr = 0;
                            const bool ok = resolve(fe, c, tf, tr);
                            follow(ok, tf, tr, c.at);
                        }
                        return nullopt;
                    };
                    return walk_files(root, calls);
                }

                // An html set: a copy of each template for each context a
                // call of it stands in, read when the set is read; every
                // file's program becomes its copies
                optional<stencil_error> html_entries() {
                    const size_t n = set.files.size();
                    struct Built {
                        HtmlCopy copy;
                        uint32_t origin = 0;
                        uint32_t ctx = 0;
                        std::vector<StencilCall> calls;   // the copy's, in the order of its call steps
                    };
                    struct Pending {
                        uint32_t file, routine, ctx, copy;
                    };
                    std::vector<std::vector<Built>> built(n);
                    std::vector<std::map<std::pair<uint32_t, uint32_t>, uint32_t>> index(n);
                    std::vector<std::string> extra(n);
                    std::vector<HtmlStencilBuilder::SplitHeads> heads(n);
                    HtmlCtxTable table;
                    std::vector<Pending> queue;
                    size_t original = 0;
                    for (size_t f = 0; f < n; ++f) {
                        original += state(f).n_steps;
                    }
                    const size_t budget = HtmlMaxExpansion * original + 64;
                    size_t total = 0;
                    auto want = [&](uint32_t f, uint32_t r, uint32_t ctx) -> uint32_t {
                        auto [i, fresh] = index[f].try_emplace({r, ctx}, uint32_t(built[f].size()));
                        if (fresh) {
                            built[f].emplace_back();
                            built[f].back().origin = r;
                            built[f].back().ctx = ctx;
                            queue.push_back({f, r, ctx, i->second});
                        }
                        return i->second;
                    };
                    auto drain = [&]() -> optional<stencil_error> {
                        while (!queue.empty()) {
                            Pending p = queue.back();
                            queue.pop_back();
                            const stencil& file = set.files[p.file];
                            const StencilState& st = state(p.file);
                            const StencilRoutine& r = st.links->routines[p.routine];
                            const HtmlCtx start = table.list[p.ctx];
                            HtmlCopy copy;
                            if (auto e = html_compile(file, st.source.as_string_view(), r.begin, size_t(r.begin) + r.size, start,
                                                      extra[p.file], copy, heads[p.file])) {
                                return StencilSetAccess::with_file(*e, names[p.file]);
                            }
                            const bool main_entry = p.routine == 0 && start == HtmlCtx();
                            if (main_entry) {
                                if (!(copy.end.state == HsText) && copy.ends) {
                                    return error_in(st.source.as_string_view(), st.source.size(),
                                                    "the template ends inside a tag, an attribute, a script, a "
                                                    "style or a comment", names[p.file]);
                                }
                            } else if (copy.ends && !html_same_end(copy.end, start)) {
                                return error_in(st.source.as_string_view(), r.at, "a template that ends in another HTML "
                                                "context than the one it is called in", names[p.file]);
                            }
                            std::vector<StencilCall> calls;
                            for (auto& c : copy.calls) {
                                StencilCall call = st.links->calls[c.call];
                                call.ctx = table.id(c.ctx);
                                if (call.target != NoRoutine) {
                                    call.target = want(call.file, call.target, call.ctx);
                                }
                                calls.push_back(call);
                            }
                            total += copy.steps.size();
                            if (total > budget) {
                                return error_in(st.source.as_string_view(), r.at, "templates entered in so many HTML contexts "
                                                "that their copies pass 16 times the templates", names[p.file]);
                            }
                            built[p.file][p.copy].copy = std::move(copy);
                            built[p.file][p.copy].calls = std::move(calls);
                        }
                        return nullopt;
                    };
                    const uint32_t text_ctx = table.id(HtmlCtx());
                    uint32_t fe = 0;
                    auto root = [&](StencilSetEntry& e, uint32_t& r) -> optional<stencil_error> {
                        fe = e.file;
                        r = want(e.file, e.routine, text_ctx);
                        e.routine = r;
                        return drain();
                    };
                    auto calls = [&](uint32_t f, uint32_t k, auto& follow) -> optional<stencil_error> {
                        for (size_t m = 0; m < built[f][k].calls.size(); ++m) {
                            const StencilCall c = built[f][k].calls[m];
                            const auto& defs = set.defines[fe];
                            auto d = std::lower_bound(defs.begin(), defs.end(),
                                                      std::pair<uint32_t, uint32_t>(c.name_id, 0));
                            if (d != defs.end() && d->first == c.name_id) {
                                const uint32_t tr = want(fe, d->second, c.ctx);
                                if (auto x = drain()) {
                                    return x;
                                }
                                follow(true, fe, tr, c.at);
                            } else {
                                follow(c.target != NoRoutine, c.file, c.target, c.at);
                            }
                        }
                        return nullopt;
                    };
                    if (auto x = walk_files(root, calls)) {
                        return x;
                    }
                    // each file's program: its copies one after another
                    set.copies.resize(n);
                    for (size_t f = 0; f < n; ++f) {
                        StencilState& st = state(f);
                        const StencilLinks& old = *st.links;
                        tracked_ptr<StencilLinks> links = make_tracked<StencilLinks>();
                        links->names = old.names;
                        // the lists at their size (DESIGN 946)
                        size_t copy_calls = 0, copy_steps = 0;
                        for (const Built& b : built[f]) {
                            copy_calls += b.calls.size();
                            copy_steps += b.copy.steps.size();
                        }
                        links->routines.reserve(built[f].size());
                        links->calls.reserve(copy_calls);
                        std::vector<StencilStep> steps;
                        steps.reserve(copy_steps);
                        for (size_t k = 0; k < built[f].size(); ++k) {
                            Built& b = built[f][k];
                            StencilRoutine r = old.routines[b.origin];
                            r.origin = b.origin;
                            r.ctx = b.ctx;
                            r.begin = uint32_t(steps.size());
                            r.size = uint32_t(b.copy.steps.size());
                            for (size_t m = 0; m < b.copy.calls.size(); ++m) {
                                b.copy.steps[b.copy.calls[m].step].b = uint32_t(links->calls.size());
                                links->calls.push_back(b.calls[m]);
                            }
                            for (auto x : b.copy.steps) {
                                if (html_targets(x.op)) {
                                    x.b += r.begin;
                                }
                                steps.push_back(x);
                            }
                            links->routines.push_back(r);
                        }
                        if (links->routines.empty()) {
                            // a file no entry reaches but its own: none (every
                            // file is an entry, so this is never so)
                            continue;
                        }
                        st.set_program(st.exprs(), st.args(), st.stages(), {steps.data(), steps.size()},
                                       {st.path_ids(), st.path_count});
                        st.links = links;
                        st.extra = string(std::string_view(extra[f]));
                        st.escaper = &html_write;
                        set.copies[f].reserve(index[f].size());
                        for (auto& [key, copy] : index[f]) {
                            set.copies[f].push_back({key.first, key.second, copy});
                        }
                        std::sort(set.copies[f].begin(), set.copies[f].end());
                    }
                    return nullopt;
                }
            };

            expected<tracked_ptr<StencilSetState>, stencil_error> set_parse(const stencil_files& files,
                                                                            const stencil_functions& table, bool html) {
                tracked_ptr<StencilSetState> set = make_tracked<StencilSetState>();
                set->html = html;
                vector<string> names;
                for (const auto& [name, source] : files) {
                    StencilReader parser{source, source.as_string_view(), table, stencil()};
                    parser.in_set = true;
                    StencilSetAccess::state(parser.out).source = source;
                    if (!parser.run() || !parser.link()) {
                        return unexpected<stencil_error>(StencilSetAccess::with_file(parser.why, name));
                    }
                    parser.finish();
                    set->files.push_back(parser.out);
                    names.push_back(name);
                }
                SetLinker linker{*set, names};
                if (auto e = linker.link()) {
                    return unexpected<stencil_error>(*e);
                }
                if (html) {
                    if (auto e = linker.html_entries()) {
                        return unexpected<stencil_error>(*e);
                    }
                } else if (auto e = linker.plain_entries()) {
                    return unexpected<stencil_error>(*e);
                }
                for (const stencil& f : set->files) {
                    set->steps += StencilSetAccess::state(f).n_steps;
                }
                return set;
            }

            const StencilSetEntry* entry_of(const StencilSetState* set, string_view name) noexcept {
                if (!set) {
                    return nullptr;
                }
                auto i = std::lower_bound(set->entries.begin(), set->entries.end(), name,
                                          [](const StencilSetEntry& e, string_view n) { return e.name < n; });
                return i != set->entries.end() && i->name == name ? &*i : nullptr;
            }

            template<class Sink>
            expected<bool, stencil_error> set_render(const StencilSetState* set, string_view name, Sink& out,
                                                     const value& data, StencilBudget& budget) {
                const StencilSetEntry* e = entry_of(set, name);
                if (!e) {
                    return unexpected<stencil_error>(stencil_error(0, 1, 1, "no template of that name in the set"));
                }
                if (e->broken) {
                    return unexpected<stencil_error>(e->error);
                }
                SetWalk walk{set, e->file};
                StencilResolver resolver{&set_resolve, &walk, set->steps};
                stencil_render<true>(StencilSetAccess::state(set->files[e->file]), e->routine, out, data, &budget,
                                     &resolver);
                if (budget.why) {
                    return unexpected<stencil_error>(stencil_error(0, 1, 1, budget.why));
                }
                return true;
            }

            expected<string, stencil_error> render_string(const StencilSetState* set, string_view name,
                                                          const value& data, StencilBudget budget) {
                char room[1024];
                growing_sink out(room, sizeof room);
                auto r = set_render(set, name, out, data, budget);
                if (!r) {
                    return unexpected<stencil_error>(r.error());
                }
                return out.text();
            }

            expected<size_t, stencil_error> render_lent(const StencilSetState* set, span<char> buffer,
                                                        string_view name, const value& data, StencilBudget budget) {
                growing_sink out(growing_sink::lent, buffer.data(), buffer.size());
                auto r = set_render(set, name, out, data, budget);
                if (!r) {
                    return unexpected<stencil_error>(r.error());
                }
                return out.size();
            }

            StencilBudget budget_of(const stencil_options& o) noexcept {
                return StencilBudget{o.max_output, o.max_steps, nullptr, o.max_depth};
            }

            vector<string> names_of(const StencilSetState* set) {
                vector<string> out;
                if (set) {
                    out.reserve(set->entries.size());
                    for (const auto& e : set->entries) {
                        out.push_back(e.name);
                    }
                }
                return out;
            }
        }
    }

    //--------------------------------------------------------------------
    // stencil_set
    //--------------------------------------------------------------------
    stencil_set::stencil_set() noexcept = default;

    expected<stencil_set, stencil_error> stencil_set::parse(const stencil_files& files) noexcept {
        return parse(files, stencil_functions::builtin());
    }

    expected<stencil_set, stencil_error> stencil_set::parse(const stencil_files& files,
                                                            const stencil_functions& functions) {
        auto s = detail::set_parse(files, functions, false);
        if (!s) {
            return unexpected<stencil_error>(s.error());
        }
        stencil_set out;
        out._s = *s;
        return out;
    }

    bool stencil_set::contains(string_view name) const noexcept {
        return detail::entry_of(_s.get(), name) != nullptr;
    }

    vector<string> stencil_set::names() const {
        return detail::names_of(_s.get());
    }

    expected<string, stencil_error> stencil_set::render(string_view name, const value& data,
                                                        const stencil_options& options) const {
        return detail::render_string(_s.get(), name, data, detail::budget_of(options));
    }

    expected<size_t, stencil_error> stencil_set::render_to(span<char> buffer, string_view name,
                                                           const value& data, const stencil_options& options) const {
        return detail::render_lent(_s.get(), buffer, name, data, detail::budget_of(options));
    }

    //--------------------------------------------------------------------
    // html_stencil_set
    //--------------------------------------------------------------------
    html_stencil_set::html_stencil_set() noexcept = default;

    expected<html_stencil_set, stencil_error> html_stencil_set::parse(const stencil_files& files) noexcept {
        return parse(files, stencil_functions::builtin());
    }

    expected<html_stencil_set, stencil_error> html_stencil_set::parse(const stencil_files& files,
                                                                      const stencil_functions& functions) {
        auto s = detail::set_parse(files, detail::html_functions(functions), true);
        if (!s) {
            return unexpected<stencil_error>(s.error());
        }
        html_stencil_set out;
        out._s = *s;
        return out;
    }

    bool html_stencil_set::contains(string_view name) const noexcept {
        return detail::entry_of(_s.get(), name) != nullptr;
    }

    vector<string> html_stencil_set::names() const {
        return detail::names_of(_s.get());
    }

    expected<string, stencil_error> html_stencil_set::render(string_view name, const value& data,
                                                             const stencil_options& options) const {
        return detail::render_string(_s.get(), name, data, detail::budget_of(options));
    }

    expected<size_t, stencil_error> html_stencil_set::render_to(span<char> buffer, string_view name,
                                                                const value& data,
                                                                const stencil_options& options) const {
        return detail::render_lent(_s.get(), buffer, name, data, detail::budget_of(options));
    }

    expected<string, stencil_error> html_stencil_set::render(string_view name, const value& data,
                                                             const html_render_options& options) const {
        if (!options.nonce.empty() && !detail::html_nonce_valid(options.nonce.as_string_view())) {
            return unexpected<stencil_error>(stencil_error(0, 1, 1, "the nonce is not 16 to 128 characters of base64"));
        }
        detail::StencilBudget budget{options.max_output, options.max_steps, nullptr, options.max_depth,
                                     options.nonce.as_string_view()};
        return detail::render_string(_s.get(), name, data, budget);
    }
}
