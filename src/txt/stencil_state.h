//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/stencil.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/keyed_hash.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        // A template of a source's own: the main one (the text outside
        // every define, routine 0), a define, or a block's body. Its steps
        // are [begin, begin + size), the last of them its ret; depth the
        // blocks open inside it at most, which a call reserves room for.
        // Its name is in StencilLinks::names. An html_stencil's program
        // holds a copy of a template for each context a call enters it in:
        // origin is then the routine of the parse it was made from, ctx
        // the context's number (the set's table; 0 for a stencil)
        inline constexpr uint32_t NoRoutine = UINT32_MAX;

        struct StencilRoutine {
            uint32_t begin = 0;
            uint32_t size = 0;
            uint32_t depth = 0;
            uint32_t name_at = 0;
            uint32_t name_size = 0;
            uint32_t at = 0;            // where in the source it was defined
            uint32_t origin = 0;
            uint32_t ctx = 0;
        };

        // A {{ template }} or a {{ block }}: the name it calls, where it
        // stands, and the routine it leads to — of this program where the
        // parse could link it (always, for a template of its own), or in
        // a set the file and the routine linked for every entry that does
        // not define the name itself (NoRoutine: only those that do)
        struct StencilCall {
            uint32_t name_at = 0;
            uint32_t name_size = 0;
            uint32_t at = 0;
            uint32_t target = NoRoutine;
            uint32_t name_id = 0;       // a set's number of the name
            uint32_t ctx = 0;           // html: the context of the call, a number of the set's table
            uint32_t file = 0;          // a set: the file of target
        };

        // The templates of a program that has defines or calls, and its
        // calls: kept beside the program in an object of its own, so that a
        // template with neither (nearly all) pays a word; its lists in
        // managed memory, as the object (DESIGN 886)
        struct StencilLinks {
            vector<StencilRoutine> routines;   // [0] the main template
            vector<StencilCall> calls;
            vector<char> names;                // the names' bytes

            SGCL_INLINE_HOT std::string_view name_of(const StencilRoutine& r) const noexcept {
                return std::string_view(names.data() + r.name_at, r.name_size);
            }
            SGCL_INLINE_HOT std::string_view name_of(const StencilCall& c) const noexcept {
                return std::string_view(names.data() + c.name_at, c.name_size);
            }
        };

        struct StencilState {
        // The program is written once, at its size, from the scratch the
        // parse builds it in (detail::StencilParser::scratch): growing these
        // vectors a step at a time left a managed buffer behind at every
        // doubling, seven of the thirteen objects a small template made.
        //
        // Its five arrays — the path's name ids, the expressions, the
        // stages' arguments, the stages and the steps, plain data aligned to
        // four bytes — are one buffer, read through the accessors below
        // (regress-txt2: four vectors of 24 bytes each, a fifth for a long
        // path and 64 bytes of inline path ids made a state of 296 bytes
        // and up to five buffers a parse, the parse's memory 11..27 % over
        // the base's; now a state of 144 bytes and one buffer)
        string source;
        dynamic_array<std::byte> program;
        uint32_t n_exprs = 0;
        uint32_t n_args = 0;
        uint32_t n_stages = 0;
        uint32_t n_steps = 0;
        uint32_t path_count = 0;
        // How deep the blocks go, worked out where the source is read.
        // A render keeps one frame and one value per open block and
        // reserves both to this before it starts, so nothing it holds a
        // pointer into can move under it and no render allocates for its
        // own bookkeeping at all. Beside the counts, in the four bytes
        // after them: links below then keeps the state at 144 bytes
        // (c1-g2-perf: 152 with depth after the escaper)
        uint32_t depth = 0;
        // a path's names: each distinct name once, and the path's
        // segments as indices of them (close-txt T14: a string a segment)
        vector<string> names;
        vector<value> literals;
        vector<stencil_function> functions;
        // html_stencil's: the text it rewrote (comments dropped, a lone
        // < escaped) and how it writes a value; empty and null for a
        // stencil, whose walk never meets the two steps that read them
        string extra;
        detail::StencilEscaper escaper = nullptr;
        // The templates and calls, where the source has any: null for a
        // source without define, block or template
        tracked_ptr<StencilLinks> links;

        // One of the arrays: where it starts in the buffer and its count
        template<class T>
        struct Run {
            const T* first = nullptr;
            size_t count = 0;

            SGCL_INLINE_HOT const T* data() const noexcept {
                return first;
            }
            SGCL_INLINE_HOT size_t size() const noexcept {
                return count;
            }
            SGCL_INLINE_HOT const T& operator[](size_t i) const noexcept {
                return first[i];
            }
            SGCL_INLINE_HOT const T* begin() const noexcept {
                return first;
            }
            SGCL_INLINE_HOT const T* end() const noexcept {
                return first + count;
            }
        };

        static_assert(alignof(StencilExpr) <= 4 && sizeof(StencilExpr) % 4 == 0);
        static_assert(alignof(StencilStage) <= 4 && sizeof(StencilStage) % 4 == 0);
        static_assert(alignof(StencilStep) <= 4 && sizeof(StencilStep) % 4 == 0);
        static_assert(std::is_trivially_copyable_v<StencilExpr> && std::is_trivially_copyable_v<StencilStage>
                      && std::is_trivially_copyable_v<StencilStep>);

        // The path's ids first, at the buffer's start: they are read for
        // every field a render writes, the other arrays once a render or
        // once a stage
        SGCL_INLINE_HOT size_t _exprs_at() const noexcept {
            return size_t(path_count) * sizeof(uint32_t);
        }
        SGCL_INLINE_HOT size_t _args_at() const noexcept {
            return _exprs_at() + size_t(n_exprs) * sizeof(StencilExpr);
        }
        SGCL_INLINE_HOT size_t _stages_at() const noexcept {
            return _args_at() + size_t(n_args) * sizeof(StencilExpr);
        }
        SGCL_INLINE_HOT size_t _steps_at() const noexcept {
            return _stages_at() + size_t(n_stages) * sizeof(StencilStage);
        }
        template<class T>
        SGCL_INLINE_HOT const T* _in(size_t at) const noexcept {
            return reinterpret_cast<const T*>(program.data() + at);
        }

        SGCL_INLINE_HOT Run<StencilExpr> exprs() const noexcept {
            return {_in<StencilExpr>(_exprs_at()), n_exprs};
        }
        SGCL_INLINE_HOT Run<StencilExpr> args() const noexcept {
            return {_in<StencilExpr>(_args_at()), n_args};
        }
        SGCL_INLINE_HOT Run<StencilStage> stages() const noexcept {
            return {_in<StencilStage>(_stages_at()), n_stages};
        }
        SGCL_INLINE_HOT Run<StencilStep> steps() const noexcept {
            return {_in<StencilStep>(_steps_at()), n_steps};
        }
        SGCL_INLINE_HOT const uint32_t* path_ids() const noexcept {
            return _in<uint32_t>(0);
        }

        // The five arrays written into a buffer of their size (the parse's
        // finish; html_stencil's rewrite of the steps). The sources may be
        // the arrays of this buffer: the new one is filled before it
        // replaces it
        void set_program(Run<StencilExpr> e, Run<StencilExpr> a, Run<StencilStage> st, Run<StencilStep> t,
                         Run<uint32_t> path) {
            const size_t bytes = path.count * sizeof(uint32_t) + e.count * sizeof(StencilExpr)
                               + a.count * sizeof(StencilExpr) + st.count * sizeof(StencilStage)
                               + t.count * sizeof(StencilStep);
            dynamic_array<std::byte> block(bytes);
            std::byte* at = block.data();
            auto put = [&](const void* from, size_t n) {
                if (n) {
                    sgcl::detail::copy_bytes(at, from, n);
                    at += n;
                }
            };
            put(path.first, path.count * sizeof(uint32_t));
            put(e.first, e.count * sizeof(StencilExpr));
            put(a.first, a.count * sizeof(StencilExpr));
            put(st.first, st.count * sizeof(StencilStage));
            put(t.first, t.count * sizeof(StencilStep));
            program = std::move(block);
            n_exprs = uint32_t(e.count);
            n_args = uint32_t(a.count);
            n_stages = uint32_t(st.count);
            n_steps = uint32_t(t.count);
            path_count = uint32_t(path.count);
        }
        };

        // What the library's other parts reach of a stencil: its state, and
        // a stencil made of one
        struct StencilSetAccess {
            SGCL_INLINE_HOT static StencilState& state(const stencil& s) noexcept {
                return *s._s;
            }
            SGCL_INLINE_HOT static const tracked_ptr<StencilState>& handle(const stencil& s) noexcept {
                return s._s;
            }
            // the same error placed in a file of a set
            SGCL_INLINE_HOT static stencil_error with_file(const stencil_error& e, const string& file) noexcept {
                return stencil_error(e._offset, e._line, e._column, e._reason, file);
            }
        };

        // How a render of a set leads a call to its template: the entry's
        // defines first, then the routine the set linked (stencil_set.cpp).
        // False where neither has the name: the render's error
        struct StencilResolver {
            bool (*resolve)(const void* self, const StencilState& st, uint32_t call, const StencilState*& to,
                            uint32_t& routine) noexcept;
            const void* self;
            size_t steps;   // the steps of every program of the set, which its calls may reach (the call room's bound)
        };

        // The room of a render's calls (stencil.cpp: CallRoom): the blocks it
        // holds open at once and the calls standing, each a dot (a range's
        // block a frame and up to two owned values beside, a with's and a
        // call's one owned value: at most 112 bytes), at most 4 a step of the
        // program (a set's: all its files') and 8192 (DESIGN 946). A call
        // grows the room by the depth of the blocks of the template it runs,
        // so a template that calls itself inside D blocks (ranges or withs)
        // held D blocks a level, max_depth levels deep: 750 KB of source
        // rendered into 1.6 GB, 630 KB of withs into 1.07 GB. The bound counts
        // the dots, which every block of either kind pushes. A call past the
        // room is refused as a call past max_depth is (the limited render's
        // error, the plain render's call writing nothing): one mechanism.
        // Every template of a depth d calling itself 256 deep fits while
        // d < 32, and any whose calls hold no more open blocks than 4 a step
        // of its program. Beside the room, a render at the floor holds the
        // values its open blocks keep: in builds with assertions up to about
        // 1.3 MB of withs', 2.3 MB of list ranges' and 6.2 MB of mapping
        // ranges' (each with its row object), measured (tests/fuzz/memory_bounds.txt)
        inline constexpr size_t CallRoomPerStep = 4;
        inline constexpr size_t CallRoomFloor = 8192;

        // The render of every template, lone, html or a set's: the program
        // of `st` from its routine `routine` (0: the main one), the page into
        // room. Limited: within the budget (its why set where it stopped);
        // the plain one is the walk it was, and its calls go no deeper than
        // stencil_options' default max_depth (a call past it writes nothing)
        template<bool Limited>
        void stencil_render(const StencilState& st, uint32_t routine, growing_sink& room, const value& data,
                            StencilBudget* budget, const StencilResolver* set);

        struct StencilReader {
            const string& src;
            std::string_view text;
            const stencil_functions& functions;
            stencil out;
            stencil_error why = stencil_error(0, 1, 1, "");

            // The block being read, and the fixing up it is owed
            struct open_block {
                enum class kind : uint8_t { branch, loop, with, define };

                kind what = kind::branch;
                size_t at = 0;                  // where in the source it was opened
                size_t cond = size_t(-1);       // the step to be told where to go when its arm ends
                size_t body = 0;                // where the body of a loop starts
                bool had_else = false;
                size_t jumps_from = 0;          // its jumps waiting for the end: jumps[jumps_from...]
            };

            // What the parse builds the program in, and the blocks still
            // open: plain memory lent by the thread (detail/lent.h), since
            // none of it holds a pointer and none of it leaves the parse but
            // by the one copy of the program at its size. The jumps waiting
            // for the end of their block are one stack for all the blocks, as
            // the blocks close in the order they opened backwards.
            // A define or a block's body being read: where its steps begin,
            // the blocks open around it (its depth counts those inside), the
            // deepest it went, its name, where it stands
            struct open_routine {
                size_t start = 0;
                size_t base = 0;
                size_t depth = 0;
                size_t at = 0;
                uint32_t name_at = 0;
                uint32_t name_size = 0;
            };

            struct scratch {
                detail::ScratchVector<detail::StencilStep> steps;
                detail::ScratchVector<detail::StencilExpr> exprs;
                detail::ScratchVector<detail::StencilStage> stages;
                detail::ScratchVector<detail::StencilExpr> args;
                detail::ScratchVector<open_block> open;
                detail::ScratchVector<size_t> jumps;
                detail::ScratchVector<uint32_t> path;
                detail::ScratchVector<std::string_view> names;   // the names' bytes in the source

                template<class F>
                friend void lent_each(scratch& s, F& f) noexcept {
                    f(s.steps);
                    f(s.exprs);
                    f(s.stages);
                    f(s.args);
                    f(s.open);
                    f(s.jumps);
                    f(s.path);
                    f(s.names);
                }
            };

            // What only a source with define, block or template reads into:
            // lent at the first of them, so that a source without (nearly
            // all) neither takes nor gives back its arrays (c1-g2-perf: in
            // the scratch above they were a parse's fixed cost)
            struct routine_scratch {
                detail::ScratchVector<open_routine> routines;    // the defines and blocks being read
                detail::ScratchVector<detail::StencilStep> bodies;   // the steps of those read, each from 0
                detail::ScratchVector<StencilRoutine> made;      // those read: begin in bodies
                detail::ScratchVector<StencilCall> calls;
                detail::ScratchVector<char> names;               // the names of the templates, their bytes

                template<class F>
                friend void lent_each(routine_scratch& s, F& f) noexcept {
                    f(s.routines);
                    f(s.bodies);
                    f(s.made);
                    f(s.calls);
                    f(s.names);
                }
            };

            detail::Lent<scratch> work{};   // braced, so that the aggregate below names four fields and not ten
            detail::ScratchVector<detail::StencilStep>& steps = work->steps;
            detail::ScratchVector<detail::StencilExpr>& exprs = work->exprs;
            detail::ScratchVector<detail::StencilStage>& stages = work->stages;
            detail::ScratchVector<detail::StencilExpr>& args = work->args;
            detail::ScratchVector<open_block>& open = work->open;
            detail::ScratchVector<size_t>& jumps = work->jumps;
            detail::ScratchVector<uint32_t>& path = work->path;
            detail::ScratchVector<std::string_view>& names = work->names;
            size_t depth = 0;
            // The defines, blocks and calls: none until the first of them
            optional<detail::Lent<routine_scratch>> routine_work;
            // A file of a set: a call of a name the file does not define is
            // linked by the set, not refused here
            bool in_set = false;
            // the names met so far, each the index of its string in names
            // (the source chooses them: the keyed hash)
            // A template names a handful: the first FewNames are looked up
            // in place, the map is built only past them (regression
            // analysis 2026-10-14: the map's allocations were most of a
            // short parse); the names are copied into the template once,
            // at their number, by finish
            static constexpr size_t FewNames = 16;
            std::unordered_map<std::string_view, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> name_ids;

            // the index of a path's name, added when new
            SGCL_INLINE_HOT static bool same_name(std::string_view a, std::string_view b) noexcept {
                if (a.size() != b.size()) {
                    return false;
                }
                size_t k = 0;
                while (k < a.size() && a[k] == b[k]) {
                    ++k;
                }
                return k == a.size();
            }

            uint32_t name_id(std::string_view name) noexcept {
                const size_t count = names.size();
                if (count <= FewNames) {
                    // names are short: their bytes compared in place, not by a call to memcmp
                    // for each (reg-txt2: those calls were the parse's largest cost past base)
                    for (size_t k = 0; k < count; ++k) {
                        if (same_name(names[k], name)) {
                            return uint32_t(k);
                        }
                    }
                    if (count < FewNames) {
                        names.push_back(name);
                        return uint32_t(count);
                    }
                    for (size_t k = 0; k < count; ++k) {
                        name_ids.emplace(names[k], uint32_t(k));
                    }
                }
                auto [id, fresh] = name_ids.try_emplace(name, uint32_t(count));
                if (fresh) {
                    names.push_back(name);
                }
                return id->second;
            }

            // The steps whose b is a step: moved with them
            SGCL_INLINE_HOT static bool targets(detail::StencilOp op) noexcept {
                return op == detail::StencilOp::branch || op == detail::StencilOp::jump
                    || op == detail::StencilOp::enter || op == detail::StencilOp::loop
                    || op == detail::StencilOp::repeat;
            }

            // The templates read put after the main one, which ends in a
            // ret, and every call linked to the template of its name (in a
            // set, those the file does not define are left to the set)
            SGCL_INLINE_HOT bool link() {
                if (!routine_work && !in_set) {
                    return true;   // a file of a set has its table always: others may call it
                }
                return link_routines();
            }

            // The defines, blocks and calls being read: lent at the first
            SGCL_INLINE_HOT routine_scratch& routine() noexcept {
                if (!routine_work) [[unlikely]] {
                    routine_work.emplace();
                }
                return **routine_work;
            }

            bool link_routines() {
                routine_scratch& rw = routine();
                const auto& bodies = rw.bodies;
                const auto& made = rw.made;
                const auto& calls = rw.calls;
                const std::string_view call_names(rw.names.data(), rw.names.size());
                if (made.empty() && calls.empty() && !in_set) {
                    return true;
                }
                tracked_ptr<StencilLinks> links = make_tracked<StencilLinks>();
                // the lists at their size: managed, a list grown by doubling
                // leaves every smaller room to the collector (DESIGN 946)
                links->routines.reserve(made.size() + 1);
                links->calls.reserve(calls.size());
                emit(detail::StencilOp::ret, 0, 0);
                StencilRoutine main;
                main.size = uint32_t(steps.size());
                main.depth = uint32_t(depth);
                links->routines.push_back(main);
                const size_t base = steps.size();
                for (const auto& b : bodies) {
                    steps.push_back(b);
                }
                for (StencilRoutine r : made) {
                    r.begin = uint32_t(base + r.begin);
                    for (size_t k = r.begin; k < size_t(r.begin) + r.size; ++k) {
                        if (targets(steps[k].op)) {
                            steps[k].b += r.begin;
                        }
                    }
                    links->routines.push_back(r);
                }
                links->names.assign(call_names.begin(), call_names.end());
                // The defines by name: sorted once, a name defined twice
                // found beside its twin and every call's by a binary search
                // (DESIGN 548 addendum; a scan of every define for each
                // define and each call made 20 000 of each 0.8 s)
                std::vector<uint32_t> by_name(links->routines.size() - 1);
                for (size_t k = 0; k < by_name.size(); ++k) {
                    by_name[k] = uint32_t(k + 1);
                }
                const StencilLinks& l = *links;
                std::stable_sort(by_name.begin(), by_name.end(), [&](uint32_t a, uint32_t b) {
                    return l.name_of(l.routines[a]) < l.name_of(l.routines[b]);
                });
                // the first define (in the source) that repeats an earlier name
                size_t twice = NoRoutine;
                for (size_t k = 1; k < by_name.size(); ++k) {
                    if (l.name_of(l.routines[by_name[k]]) == l.name_of(l.routines[by_name[k - 1]])) {
                        twice = std::min<size_t>(twice, l.routines[by_name[k]].at);
                    }
                }
                if (twice != NoRoutine) {
                    return fail(twice, "a template defined twice in one file");
                }
                for (StencilCall c : calls) {
                    std::string_view name = call_names.substr(c.name_at, c.name_size);
                    auto k = std::lower_bound(by_name.begin(), by_name.end(), name, [&](uint32_t r, std::string_view n) {
                        return l.name_of(l.routines[r]) < n;
                    });
                    if (k != by_name.end() && l.name_of(l.routines[*k]) == name) {
                        c.target = *k;
                    }
                    if (c.target == NoRoutine && !in_set) {
                        // Known where the file is read: no lookup at render
                        // that could find nothing
                        return fail(c.at, "no template of that name");
                    }
                    links->calls.push_back(c);
                }
                out._s->links = links;
                return true;
            }

            // The program, built, copied into the template at its size
            SGCL_INLINE_HOT void finish() noexcept {
                auto& state = *out._s;
                state.set_program({exprs.data(), exprs.size()}, {args.data(), args.size()}, {stages.data(), stages.size()},
                                  {steps.data(), steps.size()}, {path.data(), path.size()});
                if (!names.empty()) {
                    // made in place, at its size: no row of empty strings
                    // written first and replaced, no vector moved in
                    state.names.reserve(names.size());
                    for (auto name : names) {
                        state.names.emplace_back(name.data(), name.size());
                    }
                }
                out._s->depth = uint32_t(depth);
            }

            bool fail(size_t at, const char* reason) noexcept {
                size_t line = 1;
                size_t column = 1;
                for (size_t i = 0; i < at && i < text.size(); ++i) {
                    if (text[i] == '\n') {
                        ++line;
                        column = 1;
                    } else {
                        ++column;
                    }
                }
                why = stencil_error(at, line, column, reason);
                return false;
            }

            SGCL_INLINE_HOT static bool is_space(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
            }

            // A name of the template's own language: what may stand as one
            // step of a path or as the name of a function. Deliberately
            // narrow — letters, digits and an underscore — because a name
            // that may hold anything cannot be told from the syntax around
            // it, and a mapping whose keys are sentences is reached through
            // the data and not through a path.
            SGCL_INLINE_HOT static bool is_name_char(char c) noexcept {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                    || (c >= '0' && c <= '9') || c == '_';
            }

            SGCL_INLINE_HOT void emit(detail::StencilOp op, uint32_t a, uint32_t b) noexcept {
                detail::StencilStep s;
                s.op = op;
                s.a = a;
                s.b = b;
                steps.push_back(s);
            }

            SGCL_INLINE_HOT size_t here() const noexcept {
                return steps.size();
            }

            //----------------------------------------------------------------
            // The pieces of an expression
            //----------------------------------------------------------------
            // A run of text in quotes, with the escapes a person writing a
            // template would expect. The characters are copied out, since
            // an escape means the value is not a run of the source.
            bool read_quoted(size_t& at, size_t end, string& made) noexcept {
                std::string room;
                if (!read_quoted_into(at, end, room)) {
                    return false;
                }
                made = string(room.data(), room.size());
                return true;
            }

            // The same, its bytes appended to `room` (a template's name goes
            // straight into the names' bytes: no managed string a name)
            template<class Room>
            bool read_quoted_into(size_t& at, size_t end, Room& room) noexcept {
                char quote = text[at];
                ++at;
                while (at < end) {
                    char c = text[at];
                    if (c == quote) {
                        ++at;
                        return true;
                    }
                    if (c == '\\' && at + 1 < end) {
                        char e = text[at + 1];
                        switch (e) {
                            case 'n':  room.push_back('\n'); break;
                            case 't':  room.push_back('\t'); break;
                            case 'r':  room.push_back('\r'); break;
                            case '\\': room.push_back('\\'); break;
                            case '"':  room.push_back('"'); break;
                            case '\'': room.push_back('\''); break;
                            default:   return fail(at, "an escape nobody knows");
                        }
                        at += 2;
                        continue;
                    }
                    room.push_back(c);
                    ++at;
                }
                return fail(at, "the text is not closed");
            }

            // One operand: a literal, or a path from the dot or from the
            // root. What is not one of those is refused here rather than
            // read as a name and found missing at render, when whoever
            // could fix it is no longer looking.
            bool read_operand(size_t& at, size_t end, detail::StencilExpr& e) noexcept {
                while (at < end && is_space(text[at])) {
                    ++at;
                }
                if (at >= end) {
                    return fail(at, "a value was expected");
                }
                char c = text[at];
                if (c == '"' || c == '\'') {
                    string made;
                    if (!read_quoted(at, end, made)) {
                        return false;
                    }
                    e.from = detail::StencilExpr::origin::literal;
                    e.lit = uint32_t(out._s->literals.size());
                    out._s->literals.push_back(value(made));
                    return true;
                }
                if (c == '-' || (c >= '0' && c <= '9')) {
                    size_t from = at;
                    if (text[at] == '-') {
                        ++at;
                    }
                    bool real = false;
                    while (at < end && ((text[at] >= '0' && text[at] <= '9') || text[at] == '.'
                                        || text[at] == 'e' || text[at] == 'E'
                                        || ((text[at] == '-' || text[at] == '+') && at > from
                                            && (text[at - 1] == 'e' || text[at - 1] == 'E')))) {
                        real = real || text[at] == '.' || text[at] == 'e' || text[at] == 'E';
                        ++at;
                    }
                    auto number = text.substr(from, at - from);
                    value made;
                    if (real) {
                        double d = 0;
                        auto r = std::from_chars(number.data(), number.data() + number.size(), d);
                        if (r.ec != std::errc() || r.ptr != number.data() + number.size()) {
                            return fail(from, "that is not a number");
                        }
                        made = value(d);
                    } else {
                        long long v = 0;
                        auto r = std::from_chars(number.data(), number.data() + number.size(), v);
                        if (r.ec != std::errc() || r.ptr != number.data() + number.size()) {
                            return fail(from, "that is not a number");
                        }
                        made = value(v);
                    }
                    e.from = detail::StencilExpr::origin::literal;
                    e.lit = uint32_t(out._s->literals.size());
                    out._s->literals.push_back(made);
                    return true;
                }
                // A path. `$` starts at the root of the data whatever block
                // it stands in, which is the only way out of a range; a
                // leading dot is the element being walked, and so is a name
                // with no dot before it — the shorthand this has that Go
                // does not, where a bare name is a function call.
                if (c == '$') {
                    e.from = detail::StencilExpr::origin::root;
                    ++at;
                } else {
                    e.from = detail::StencilExpr::origin::dot;
                    if (c == '.') {
                        // `.` alone is the element itself
                        if (at + 1 >= end || !is_name_char(text[at + 1])) {
                            ++at;
                            e.path_at = uint32_t(path.size());
                            e.path_size = 0;
                            return true;
                        }
                    }
                }
                e.path_at = uint32_t(path.size());
                e.path_size = 0;
                bool first = true;
                while (at < end) {
                    if (text[at] == '.') {
                        ++at;
                    } else if (!first) {
                        break;
                    }
                    if (at >= end || !is_name_char(text[at])) {
                        if (first && e.from == detail::StencilExpr::origin::root) {
                            return true;            // `$` alone is the whole of the data
                        }
                        return fail(at, "a name was expected after the dot");
                    }
                    size_t from = at;
                    while (at < end && is_name_char(text[at])) {
                        ++at;
                    }
                    path.push_back(name_id(text.substr(from, at - from)));
                    ++e.path_size;
                    first = false;
                    if (at >= end || text[at] != '.') {
                        break;
                    }
                }
                if (!e.path_size && e.from == detail::StencilExpr::origin::dot) {
                    return fail(at, "a value was expected");
                }
                return true;
            }

            // A whole field: an operand, the functions it is piped through,
            // and — where one is allowed — the specification after the
            // colon, which is read by format.h's own reader and by nothing
            // written here.
            bool read_expr(size_t from, size_t to, uint32_t& made, bool spec_allowed) {
                detail::StencilExpr e;
                size_t body_end = to;
                if (spec_allowed) {
                    // The first colon standing outside quotes ends the
                    // expression: neither a path nor the name of a function
                    // may hold one, and a literal that does is in quotes,
                    // which this walks past.
                    char quote = 0;
                    for (size_t i = from; i < to; ++i) {
                        char c = text[i];
                        if (quote) {
                            if (c == '\\') {
                                ++i;
                            } else if (c == quote) {
                                quote = 0;
                            }
                            continue;
                        }
                        if (c == '"' || c == '\'') {
                            quote = c;
                            continue;
                        }
                        if (c == ':') {
                            body_end = i;
                            break;
                        }
                    }
                }
                size_t at = from;
                if (!read_operand(at, body_end, e)) {
                    return false;
                }
                e.pipe_at = uint32_t(stages.size());
                e.pipe_size = 0;
                for (;;) {
                    while (at < body_end && is_space(text[at])) {
                        ++at;
                    }
                    if (at >= body_end) {
                        break;
                    }
                    if (text[at] != '|') {
                        return fail(at, "a bar was expected between a value and a function");
                    }
                    ++at;
                    while (at < body_end && is_space(text[at])) {
                        ++at;
                    }
                    size_t name_from = at;
                    while (at < body_end && is_name_char(text[at])) {
                        ++at;
                    }
                    if (at == name_from) {
                        return fail(at, "the name of a function was expected");
                    }
                    string name(text.data() + name_from, at - name_from);
                    auto fn = functions.find(name);
                    if (!fn) {
                        // Found here and not at render, so that a template
                        // calling a function nobody wrote is a thing the
                        // program learns when it reads the file
                        return fail(name_from, "no function of that name");
                    }
                    detail::StencilStage stage;
                    stage.fn = uint32_t(out._s->functions.size());
                    stage.name_at = uint32_t(name_from);
                    stage.name_size = uint32_t(at - name_from);
                    out._s->functions.push_back(*fn);
                    stage.args_at = uint32_t(args.size());
                    stage.args_size = 0;
                    for (;;) {
                        while (at < body_end && is_space(text[at])) {
                            ++at;
                        }
                        if (at >= body_end || text[at] == '|') {
                            break;
                        }
                        if (stage.args_size == detail::MaxArgs) {
                            return fail(at, "too many arguments to one function");
                        }
                        detail::StencilExpr arg;
                        if (!read_operand(at, body_end, arg)) {
                            return false;
                        }
                        args.push_back(arg);
                        ++stage.args_size;
                    }
                    stages.push_back(stage);
                    ++e.pipe_size;
                }
                if (body_end < to) {
                    // Everything after the colon is format.h's to read, and
                    // it is read by format.h: the same reader, the same
                    // grammar, the same refusals. A nested specification is
                    // opened only for a value that holds other values, and
                    // a value here may hold them, so a second colon is
                    // always offered.
                    std::string_view body = text.substr(body_end + 1, to - body_end - 1);
                    std::string_view nested;
                    if (!detail::read_spec(body, e.spec, nested, true)) {
                        return fail(body_end + 1, "that is not a specification");
                    }
                    if (nested.data()) {
                        e.has_nested = true;
                        e.nested_at = uint32_t(nested.data() - text.data());
                        e.nested_size = uint32_t(nested.size());
                    }
                }
                made = uint32_t(exprs.size());
                exprs.push_back(e);
                return true;
            }

            //----------------------------------------------------------------
            // The actions
            //----------------------------------------------------------------
            // A keyword, and not merely a name that starts with its
            // letters. The end of the action bounds it rather than the end
            // of the source, which is the whole of the difference between
            // {{end}} being read as the keyword and being read as a path
            // called "end": what follows it is a brace, not a space, and
            // only `to` knows that the action stops there.
            SGCL_INLINE_HOT bool word_at(size_t at, size_t to, std::string_view word) const noexcept {
                if (to - at < word.size()) {
                    return false;
                }
                // the bytes in place (to <= text.size(), checked above): compare(at, n,
                // word) is a call of its own for its range check
                if (std::string_view(text.data() + at, word.size()) != word) {
                    return false;
                }
                size_t after = at + word.size();
                return after == to || is_space(text[after]);
            }

            // The keyword that opens an action, told by its first letter
            // before its bytes are compared
            SGCL_INLINE_HOT bool keyword(size_t at, size_t to, std::string_view word) const noexcept {
                return text[at] == word[0] && word_at(at, to, word);
            }

            // Whether an action may open with a keyword at all: none is
            // shorter than two letters, and each starts with one of these
            // seven. A value (nearly every action) skips all eight on this
            // one test (c1-g2-perf: with define, template and block the
            // eight compares were a parse's largest cost past the base)
            SGCL_INLINE_HOT bool may_be_keyword(size_t at, size_t to) const noexcept {
                constexpr uint32_t Letters = (1u << ('b' - 'a')) | (1u << ('d' - 'a')) | (1u << ('e' - 'a'))
                                           | (1u << ('i' - 'a')) | (1u << ('r' - 'a')) | (1u << ('t' - 'a'))
                                           | (1u << ('w' - 'a'));
                const uint32_t k = uint32_t(uint8_t(text[at])) - uint32_t('a');
                return to - at >= 2 && k < 26 && ((Letters >> k) & 1u) != 0;
            }

            // How deep the blocks go in the template being read: the main
            // one's, or the innermost define's or block's
            SGCL_INLINE_HOT void count_depth() noexcept {
                if (!routine_work || (*routine_work)->routines.empty()) [[likely]] {
                    depth = std::max(depth, open.size());
                } else {
                    auto& r = (*routine_work)->routines.back();
                    r.depth = std::max(r.depth, open.size() - r.base);
                }
            }

            // The name of a template, a literal in quotes, after its keyword;
            // its bytes kept with the others
            bool read_name(size_t& at, size_t to, uint32_t& name_at, uint32_t& name_size) {
                while (at < to && is_space(text[at])) {
                    ++at;
                }
                if (at >= to || (text[at] != '"' && text[at] != '\'')) {
                    return fail(at, "the name of a template, in quotes, was expected");
                }
                auto& call_names = routine().names;
                const size_t from = call_names.size();
                if (!read_quoted_into(at, to, call_names)) {
                    call_names.resize(from);
                    return false;
                }
                name_at = uint32_t(from);
                name_size = uint32_t(call_names.size() - from);
                return true;
            }

            // {{ template "name" }} and {{ template "name" pipeline }}, and
            // the call a block makes of its own body: a step that runs the
            // template with the value as its dot (none: nothing)
            bool call_of(size_t from, size_t at, size_t to, bool needs_value, uint32_t& name_at, uint32_t& name_size) {
                if (!read_name(at, to, name_at, name_size)) {
                    return false;
                }
                while (at < to && is_space(text[at])) {
                    ++at;
                }
                uint32_t e = detail::NoExpr;
                if (at < to) {
                    if (!read_expr(at, to, e, false)) {
                        return false;
                    }
                } else if (needs_value) {
                    return fail(at, "a block needs a value after its name");
                }
                StencilCall c;
                c.name_at = name_at;
                c.name_size = name_size;
                c.at = uint32_t(from);
                auto& calls = routine().calls;
                emit(detail::StencilOp::call, e, uint32_t(calls.size()));
                calls.push_back(c);
                return true;
            }

            // A define or a block opened: its steps begin here
            void open_routine_at(size_t from, uint32_t name_at, uint32_t name_size) {
                open_block b;
                b.jumps_from = jumps.size();
                b.what = open_block::kind::define;
                b.at = from;
                open.push_back(std::move(b));
                open_routine r;
                r.start = here();
                r.base = open.size();
                r.at = from;
                r.name_at = name_at;
                r.name_size = name_size;
                routine().routines.push_back(r);
            }

            // Its end: a ret, and the steps cut out of the template around
            // it, their targets counted from their first
            bool close_routine() {
                auto& routines = routine().routines;
                auto& bodies = routine().bodies;
                open_routine r = routines.back();
                routines.pop_back();
                emit(detail::StencilOp::ret, 0, 0);
                StencilRoutine m;
                m.begin = uint32_t(bodies.size());
                m.size = uint32_t(here() - r.start);
                m.depth = uint32_t(r.depth);
                m.name_at = r.name_at;
                m.name_size = r.name_size;
                m.at = uint32_t(r.at);
                for (size_t k = r.start; k < here(); ++k) {
                    detail::StencilStep t = steps[k];
                    if (targets(t.op)) {
                        t.b -= uint32_t(r.start);
                    }
                    bodies.push_back(t);
                }
                steps.resize(r.start);
                routine().made.push_back(m);
                return true;
            }

            bool action(size_t from, size_t to) {
                while (from < to && is_space(text[from])) {
                    ++from;
                }
                while (to > from && is_space(text[to - 1])) {
                    --to;
                }
                if (from == to) {
                    return fail(from, "an empty action");
                }
                const bool kw = may_be_keyword(from, to);
                if (kw && keyword(from, to, "if")) {
                    uint32_t e = 0;
                    if (!read_expr(from + 2, to, e, false)) {
                        return false;
                    }
                    open_block b;
                    b.jumps_from = jumps.size();
                    b.what = open_block::kind::branch;
                    b.at = from;
                    emit(detail::StencilOp::branch, e, 0);
                    b.cond = here() - 1;
                    open.push_back(std::move(b));
                    return true;
                }
                if (kw && keyword(from, to, "range")) {
                    uint32_t e = 0;
                    if (!read_expr(from + 5, to, e, false)) {
                        return false;
                    }
                    open_block b;
                    b.jumps_from = jumps.size();
                    b.what = open_block::kind::loop;
                    b.at = from;
                    emit(detail::StencilOp::loop, e, 0);
                    b.cond = here() - 1;
                    b.body = here();
                    open.push_back(std::move(b));
                    count_depth();
                    return true;
                }
                if (kw && keyword(from, to, "with")) {
                    uint32_t e = 0;
                    if (!read_expr(from + 4, to, e, false)) {
                        return false;
                    }
                    open_block b;
                    b.jumps_from = jumps.size();
                    b.what = open_block::kind::with;
                    b.at = from;
                    emit(detail::StencilOp::enter, e, 0);
                    b.cond = here() - 1;
                    open.push_back(std::move(b));
                    count_depth();
                    return true;
                }
                if (kw && keyword(from, to, "define")) {
                    if (!open.empty()) {
                        return fail(from, "a define at the top level only");
                    }
                    size_t at = from + 6;
                    uint32_t name_at = 0, name_size = 0;
                    if (!read_name(at, to, name_at, name_size)) {
                        return false;
                    }
                    while (at < to && is_space(text[at])) {
                        ++at;
                    }
                    if (at < to) {
                        return fail(at, "nothing may follow the name of a define");
                    }
                    open_routine_at(from, name_at, name_size);
                    return true;
                }
                if (kw && keyword(from, to, "template")) {
                    uint32_t name_at = 0, name_size = 0;
                    return call_of(from, from + 8, to, false, name_at, name_size);
                }
                if (kw && keyword(from, to, "block")) {
                    // A define and a call of it where it stands: the body
                    // is the default a file that defines the name replaces
                    uint32_t name_at = 0, name_size = 0;
                    if (!call_of(from, from + 5, to, true, name_at, name_size)) {
                        return false;
                    }
                    open_routine_at(from, name_at, name_size);
                    return true;
                }
                if (kw && keyword(from, to, "else")) {
                    if (open.empty()) {
                        return fail(from, "an else with nothing open");
                    }
                    auto& b = open.back();
                    if (b.what == open_block::kind::define) {
                        return fail(from, "an else in a define or a block");
                    }
                    if (b.had_else && b.cond == size_t(-1)) {
                        return fail(from, "a second else");
                    }
                    size_t rest = from + 4;
                    while (rest < to && is_space(text[rest])) {
                        ++rest;
                    }
                    bool chained = rest < to;
                    if (chained && b.what != open_block::kind::branch) {
                        return fail(rest, "only an if may be chained with else if");
                    }
                    if (chained && !word_at(rest, to, "if")) {
                        return fail(rest, "an if was expected after else");
                    }
                    // The arm that just ended jumps over everything left,
                    // and where the condition failed is here
                    if (b.what == open_block::kind::loop) {
                        emit(detail::StencilOp::repeat, 0, uint32_t(b.body));
                    } else if (b.what == open_block::kind::with) {
                        emit(detail::StencilOp::leave, 0, 0);
                    }
                    emit(detail::StencilOp::jump, 0, 0);
                    jumps.push_back(here() - 1);
                    if (b.cond != size_t(-1)) {
                        steps[b.cond].b = uint32_t(here());
                    }
                    b.had_else = true;
                    b.cond = size_t(-1);
                    if (chained) {
                        // An else if opens no block of its own: the one
                        // end that closes the chain closes all of it, so
                        // the condition of this arm simply becomes the one
                        // the block is waiting to fix up
                        uint32_t e = 0;
                        if (!read_expr(rest + 2, to, e, false)) {
                            return false;
                        }
                        emit(detail::StencilOp::branch, e, 0);
                        b.cond = here() - 1;
                    }
                    return true;
                }
                if (kw && keyword(from, to, "end")) {
                    if (open.empty()) {
                        return fail(from, "an end with nothing open");
                    }
                    auto b = std::move(open.back());
                    open.pop_back();
                    if (b.what == open_block::kind::define) {
                        return close_routine();
                    }
                    if (!b.had_else) {
                        if (b.what == open_block::kind::loop) {
                            emit(detail::StencilOp::repeat, 0, uint32_t(b.body));
                        } else if (b.what == open_block::kind::with) {
                            emit(detail::StencilOp::leave, 0, 0);
                        }
                    }
                    if (b.cond != size_t(-1)) {
                        steps[b.cond].b = uint32_t(here());
                    }
                    for (size_t k = b.jumps_from; k < jumps.size(); ++k) {
                        steps[jumps[k]].b = uint32_t(here());
                    }
                    jumps.resize(b.jumps_from);
                    return true;
                }
                uint32_t e = 0;
                if (!read_expr(from, to, e, true)) {
                    return false;
                }
                emit(detail::StencilOp::write, e, 0);
                return true;
            }

            //----------------------------------------------------------------
            // The whole source
            //----------------------------------------------------------------
            bool run() {
                size_t n = text.size();
                size_t i = 0;
                bool trim_next = false;
                while (i < n) {
                    size_t open_at = text.find("{{", i);
                    size_t run_from = i;
                    size_t run_to = open_at == std::string_view::npos ? n : open_at;
                    if (trim_next) {
                        while (run_from < run_to && is_space(text[run_from])) {
                            ++run_from;
                        }
                        trim_next = false;
                    }
                    // A space after the minus is required, as it is in Go,
                    // and for the same reason: without it {{-5}} is a trim
                    // and the number five, where every reader of it sees
                    // minus five.
                    bool trims_before = open_at != std::string_view::npos
                                     && open_at + 3 < n && text[open_at + 2] == '-'
                                     && is_space(text[open_at + 3]);
                    if (trims_before) {
                        while (run_to > run_from && is_space(text[run_to - 1])) {
                            --run_to;
                        }
                    }
                    if (run_to > run_from) {
                        emit(detail::StencilOp::text, uint32_t(run_from), uint32_t(run_to - run_from));
                    }
                    if (open_at == std::string_view::npos) {
                        break;
                    }
                    size_t body = open_at + 2 + (trims_before ? 1 : 0);
                    // A comment is the whole of its action, so it is read
                    // whole: nothing inside it is looked at and a closing
                    // brace in it means nothing
                    size_t lead = body;
                    while (lead < n && is_space(text[lead])) {
                        ++lead;
                    }
                    if (lead + 1 < n && text[lead] == '/' && text[lead + 1] == '*') {
                        size_t shut = text.find("*/", lead + 2);
                        if (shut == std::string_view::npos) {
                            return fail(lead, "the comment is not closed");
                        }
                        size_t after = shut + 2;
                        while (after < n && is_space(text[after])) {
                            ++after;
                        }
                        if (after < n && text[after] == '-') {
                            trim_next = true;
                            ++after;
                        }
                        if (after + 1 >= n || text[after] != '}' || text[after + 1] != '}') {
                            return fail(after, "the comment does not end the action");
                        }
                        i = after + 2;
                        continue;
                    }
                    // The end of the action, with what stands in quotes
                    // walked past so that a brace written inside a literal
                    // does not close it
                    size_t at = body;
                    char quote = 0;
                    size_t shut = std::string_view::npos;
                    while (at + 1 < n) {
                        char c = text[at];
                        if (quote) {
                            if (c == '\\') {
                                ++at;
                            } else if (c == quote) {
                                quote = 0;
                            }
                            ++at;
                            continue;
                        }
                        if (c == '"' || c == '\'') {
                            quote = c;
                            ++at;
                            continue;
                        }
                        if (c == '}' && text[at + 1] == '}') {
                            shut = at;
                            break;
                        }
                        ++at;
                    }
                    if (shut == std::string_view::npos) {
                        return fail(open_at, "the action is not closed");
                    }
                    size_t body_to = shut;
                    if (body_to > body && text[body_to - 1] == '-'
                        && body_to - 1 > body && is_space(text[body_to - 2])) {
                        // A minus glued to what stands before it is a minus
                        // sign; one with a space in front of it is the trim
                        trim_next = true;
                        --body_to;
                    }
                    if (!action(body, body_to)) {
                        return false;
                    }
                    i = shut + 2;
                }
                if (!open.empty()) {
                    return fail(open.back().at, "a block was left open");
                }
                return true;
            }

            // stencil::parse over the source's bytes wherever they lie (a
            // fuzz harness reads them from a buffer of exactly their size):
            // bytes are the bytes of kept, and the steps keep offsets
            SGCL_INLINE_HOT static expected<stencil, stencil_error> parse(const string& kept, std::string_view bytes,
                                                                         const stencil_functions& table) {
                StencilReader parser{kept, bytes, table, stencil()};
                parser.out._s->source = kept;
                if (!parser.run() || !parser.link()) {
                    return unexpected(parser.why);
                }
                parser.finish();
                return std::move(parser.out);
            }
        };
    }
}
