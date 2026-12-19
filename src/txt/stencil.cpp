//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/stencil.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/stencil.h>
#include <src/core/detail/stack_guard.h>
#include <src/txt/stencil_state.h>
#include <sgcl/txt/case.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        constinit thread_local size_t stencil_escape_room = size_t(-1);
    }

    object::object(std::initializer_list<pair<string, value>> fields) noexcept {
        _become_object();
        auto o = _as_object();
        for (auto& f : fields) {
            o->fields.insert_or_assign(f.first, f.second);
        }
    }

    bool value::truthy() const noexcept {
        switch (kind()) {
            case value_kind::none:    return false;
            case value_kind::boolean: return *get_if<bool>(&_held);
            case value_kind::integer: return *get_if<long long>(&_held) != 0;
            case value_kind::real: {
                double d = *get_if<double>(&_held);
                return d != 0.0;
            }
            case value_kind::text:    return !get_if<string>(&_held)->empty();
            case value_kind::list:
            case value_kind::object:  return size() != 0;
        }
        return false;
    }

    namespace detail {
        constinit thread_local unsigned value_depth = 0;

        // The values of the levels open on this thread, path[1] the
        // outermost: what ValueStep::_enter compares a level with; and the
        // floor of the net of the stack left (DESIGN 1625), the lowest
        // frame address at which a level may still go deeper, read at the
        // first look of each outermost value (0 until then; 1: never cut).
        // Only this file reads it, so it has its one definition here
        // (RULES 5: an inline variable of a header is one per image in the
        // shared build)
        namespace {
            struct ValuePath {
                const void* path[MaxValueDepth + 1];
                uintptr_t floor;
            };

            constinit thread_local ValuePath value_path = {};

            SGCL_NOINLINE uintptr_t value_floor() noexcept {
                const size_t left = sgcl::detail::stack_left();
                return left == SIZE_MAX ? 1 : sgcl::detail::stack_here() - left + sgcl::detail::StackReserve;
            }
        }

        bool ValueStep::_enter(const void* held) noexcept {
            unsigned depth = ++value_depth;
            if (depth > MaxValueDepth) [[unlikely]] {
                return false;
            }
            ValuePath& on = value_path;
            if (depth == 1) {
                on.floor = 0;   // the stack this value is written on read again
            } else {
                // the net: a level below the outermost one where the stack
                // the thread has left is under the library's reserve is
                // written as one past MaxValueDepth is
                if (!on.floor) [[unlikely]] {
                    on.floor = value_floor();
                }
                if (sgcl::detail::stack_here() < on.floor) [[unlikely]] {
                    return false;
                }
            }
            for (unsigned k = 1; k < depth; ++k) {
                if (on.path[k] == held) [[unlikely]] {
                    return false;                // its own ancestor: a ring
                }
            }
            on.path[depth] = held;
            return true;
        }

        string escape_html_text(const string& text) {
            auto v = text.as_string_view();
            // The pass that asks also counts what the entities add (&amp;
            // four, &lt; and &gt; three, &quot; five, &#39; four), and the
            // text is written once into a string of that size
            size_t added = 0;
            for (char c : v) {
                added += c == '&' ? 4 : c == '<' || c == '>' ? 3 : c == '"' ? 5 : c == '\'' ? 4 : 0;
            }
            if (!added) {
                return text;
            }
            return sgcl::detail::StringAccess::filled<string>(v.size() + added, [&](char* out) {
                size_t from = 0;
                auto put = [&](const char* p, size_t n) {
                    sgcl::detail::copy_bytes(out, p, n);
                    out += n;
                };
                for (size_t i = 0; i < v.size(); ++i) {
                    std::string_view entity;
                    switch (v[i]) {
                        case '&':  entity = "&amp;"; break;
                        case '<':  entity = "&lt;"; break;
                        case '>':  entity = "&gt;"; break;
                        case '"':  entity = "&quot;"; break;
                        case '\'': entity = "&#39;"; break;
                        default:   break;
                    }
                    if (!entity.empty()) {
                        put(v.data() + from, i - from);
                        put(entity.data(), entity.size());
                        from = i + 1;
                    }
                }
                put(v.data() + from, v.size() - from);
            });
        }
    }

    stencil_functions::stencil_functions() noexcept {
        // The case mappings are the full ones of case.h — "straße"
        // upper-cases to "STRASSE", and a letter whose mapping depends
        // on what stands around it is given what stands around it —
        // because a template has no business knowing a cheaper rule than
        // the module it lives in.
        add("upper", [](const value& v, span<const value>) {
            return value(to_upper_full(v.to_string()));
        });
        add("lower", [](const value& v, span<const value>) {
            return value(to_lower_full(v.to_string()));
        });
        add("title", [](const value& v, span<const value>) {
            return value(to_title(v.to_string()));
        });
        add("trim", [](const value& v, span<const value>) {
            return value(v.to_string().trim());
        });
        add("escape_html", [](const value& v, span<const value>) {
            return value(detail::escape_html_text(v.to_string()));
        });
        // What to write where there is nothing to write. Empty and not
        // merely absent, as it is in Go: a name holding nought or no
        // characters at all takes the default too, which is what makes
        // {{ count | default "none" }} read the way it looks.
        add("default", [](const value& v, span<const value> args) {
            if (v.truthy() || args.empty()) {
                return v;
            }
            return args[0];
        });
    }

    namespace {
        // The render's own: the state read once by the walk and handed down
        // (reg2: every _s-> is a load of the handle's word and then of the
        // field, again after each call the walk makes; the header-only build
        // held these fields in the stencil itself)
        const value* stencil_resolve(const detail::StencilState& st, const detail::StencilExpr& e, const value* dot,
                                                         const value* root) noexcept {
            if (e.from == detail::StencilExpr::origin::literal) {
                return &st.literals[e.lit];
            }
            const value* v = e.from == detail::StencilExpr::origin::root ? root : dot;
            const auto& s = st;
            const uint32_t* ids = s.path_ids() + e.path_at;
            for (uint32_t i = 0; i < e.path_size; ++i) {
                if (!v) {
                    return nullptr;             // a name the data does not carry
                }
                v = detail::ValueReach::find(*v, s.names[ids[i]]);
            }
            return v;
        }

        value stencil_eval(const detail::StencilState& st, const detail::StencilExpr& e, const value* dot,
                               const value* root) {
            const value* base = stencil_resolve(st, e, dot, root);
            value held = base ? *base : value();
            for (uint32_t s = 0; s < e.pipe_size; ++s) {
                const auto& stage = st.stages()[e.pipe_at + s];
                // A stage that was written no arguments is given none, and
                // the room below is never made. Five of the six functions
                // every template has take none — upper, lower, title, trim,
                // escape_html — so this is the road and not the corner.
                //
                // What it saves is not the loop, which runs nought times
                // either way. It is that a value holds a variant with a
                // string in it, so eight of them are eight constructions
                // and eight destructions, and the compiler cannot take them
                // out: the room goes by pointer into a call it knows
                // nothing about, and after that call it cannot tell which
                // alternative any of them holds. Measured over ten rows of
                // {{ who | upper }}, both binaries in one directory under
                // names of the same length and an empty environment, best
                // of three alternated: 810.7 ns against 764.9, and with two
                // stages 1188.2 against 1066.8 — about five and a half
                // nanoseconds a stage. The same field with an argument,
                // where the room is still made, did not move.
                if (!stage.args_size) {
                    held = st.functions[stage.fn](held, span<const value>());
                    continue;
                }
                // On the stack and not in the allocator: a field is allowed
                // MaxArgs of them and the parser refused the source that
                // wrote more
                value room[detail::MaxArgs];
                for (uint32_t a = 0; a < stage.args_size; ++a) {
                    const value* av = stencil_resolve(st, st.args()[stage.args_at + a], dot, root);
                    if (av) {
                        room[a] = *av;
                    }
                }
                held = st.functions[stage.fn](held, span<const value>(room, size_t(stage.args_size)));
            }
            return held;
        }
    }

    const value* stencil::_resolve(const detail::StencilExpr& e, const value* dot,
                                                const value* root) const noexcept {
        return stencil_resolve(*_s, e, dot, root);
    }

    value stencil::_eval(const detail::StencilExpr& e, const value* dot,
                                      const value* root) const {
        return stencil_eval(*_s, e, dot, root);
    }

    expected<size_t, stencil_error> stencil::render_to(span<char> buffer, const value& data,
                                                              const stencil_options& options) const {
        growing_sink out(growing_sink::lent, buffer.data(), buffer.size());
        detail::StencilBudget budget{options.max_output, options.max_steps, nullptr, options.max_depth};
        detail::stencil_render<true>(*_s, 0, out, data, &budget, nullptr);
        if (budget.why) {
            return unexpected<stencil_error>(stencil_error(0, 1, 1, budget.why));
        }
        return out.size();
    }

    expected<string, stencil_error> stencil::render(const value& data, const stencil_options& options) const {
        char room[1024];
        growing_sink out(room, sizeof room);
        detail::StencilBudget budget{options.max_output, options.max_steps, nullptr, options.max_depth};
        detail::stencil_render<true>(*_s, 0, out, data, &budget, nullptr);
        if (budget.why) {
            return unexpected<stencil_error>(stencil_error(0, 1, 1, budget.why));
        }
        return out.text();
    }
}

namespace sgcl::inline v1::txt {
    stencil::stencil() noexcept
    : _s(make_tracked<detail::StencilState>()) {
    }

    namespace detail {
        namespace {
            // How deep the blocks may go before the walk's bookkeeping
            // stops fitting on the stack of stencil_render
            constexpr size_t InlineDepth = 4;

            // The room a walk with calls stands on. A call opens the blocks
            // of the template it runs on top of those of its caller, so the
            // room grows with the calls; grown, a dot that pointed into the
            // values it kept (the call's value, a loop's list) is moved with
            // them. Back: what a ret gives back to the caller
            struct CallRoom {
                size_t max_open = 0;   // the dots it may hold at once: a block or a call each (CallRoomPerStep, CallRoomFloor)
                vector<const value*> dots;
                vector<StencilFrame> frames;
                vector<value> owned;
                struct Back {
                    const StencilState* st;
                    size_t pc;
                    size_t n_dots;
                    size_t n_frames;
                    size_t n_owned;
                    const value* root;
                };
                std::vector<Back> back;
            };

            // The walk. Calls: the program has templates (CallRoom grows);
            // without, the three arrays are sized once and never move
            template<bool Limited, bool Calls>
            void stencil_walk(const StencilState& first, size_t first_pc, growing_sink& room, const value& data,
                              const value** dots, StencilFrame* frames, value* owned, StencilBudget* budget,
                              [[maybe_unused]] CallRoom* calls, [[maybe_unused]] const StencilResolver* set);
        }
    }

    // Where the walk keeps what it is standing on. All three are sized
    // before it starts — a loop keeps the thing it walks, and a walk over
    // a mapping keeps the row it makes as well, so two for every block
    // that can open one — and nothing they hold a pointer into can move
    // after that.
    //
    // On the stack while the blocks are shallow, which they almost always
    // are. Three vectors would be three managed allocations for the
    // bookkeeping of a page that may have no block in it at all, and that
    // was most of what a render cost: a page of literal text with no
    // action in it read 74 ns, of which about fifty were these.
    //
    // And the deep road is a call of its own rather than a branch with
    // the vectors declared beside the arrays. Merely naming them there
    // builds and unbuilds three managed objects on the frame of every
    // render, the shallow ones included, which is what the last round of
    // this left behind: an empty page 17.6 ns against 13.8 and three
    // fields 143.8 against 138.9, for a road nearly no page takes.
    //
    // A program with templates (define, block, template) is a road of its
    // own too: its room grows with the calls, and a page without them
    // never pays for that.
    namespace detail {
        namespace {
            // Past InlineDepth the vectors come back, because a template nested
            // that deep is doing enough work that three allocations do not show
            template<bool Limited>
            SGCL_NOINLINE void stencil_run_deep(const StencilState& st, growing_sink& room, const value& data,
                                                StencilBudget* budget) {
                vector<const value*> dots;
                vector<StencilFrame> frames;
                vector<value> owned;
                dots.resize(st.depth + 2);
                frames.resize(st.depth + 1);
                owned.resize(2 * st.depth + 2);
                stencil_walk<Limited, false>(st, 0, room, data, dots.data(), frames.data(), owned.data(), budget,
                                             nullptr, nullptr);
            }

            template<bool Limited>
            SGCL_NOINLINE void stencil_run_calls(const StencilState& st, uint32_t routine, growing_sink& room,
                                                 const value& data, StencilBudget* budget, const StencilResolver* set) {
                CallRoom calls;
                calls.max_open = CallRoomPerStep * (set ? set->steps : size_t(st.n_steps)) + CallRoomFloor;
                const StencilRoutine& r = st.links->routines[routine];
                calls.dots.resize(r.depth + 2);
                calls.frames.resize(r.depth + 1);
                calls.owned.resize(2 * r.depth + 3);
                stencil_walk<Limited, true>(st, r.begin, room, data, calls.dots.data(), calls.frames.data(),
                                            calls.owned.data(), budget, &calls, set);
            }
        }

        template<bool Limited>
        void stencil_render(const StencilState& st, uint32_t routine, growing_sink& room, const value& data,
                            StencilBudget* budget, const StencilResolver* set) {
            if (st.links) [[unlikely]] {
                stencil_run_calls<Limited>(st, routine, room, data, budget, set);
                return;
            }
            if (st.depth > InlineDepth) [[unlikely]] {
                stencil_run_deep<Limited>(st, room, data, budget);
                return;
            }
            const value* dots[InlineDepth + 2];
            StencilFrame frames[InlineDepth + 1];
            value owned[2 * InlineDepth + 2];
            stencil_walk<Limited, false>(st, 0, room, data, dots, frames, owned, budget, nullptr, nullptr);
        }

        template void stencil_render<true>(const StencilState&, uint32_t, growing_sink&, const value&, StencilBudget*,
                                           const StencilResolver*);
        template void stencil_render<false>(const StencilState&, uint32_t, growing_sink&, const value&, StencilBudget*,
                                            const StencilResolver*);
    }

    // A bounded walk (Limited) counts down its steps at the top of every
    // step (a step written again into grown room counts once) and sees
    // the end of its room at max_output: the room it has and the room it
    // may have are one comparison, the one every writing step already
    // makes, so a page past max_output is noticed after the step that
    // passed it, which is the last one made, and no room is grown for it.
    // The limits bound the template's work, not one value's: a value the
    // program built with its parts shared many times over is written whole
    // by the one step that writes it. The plain walk has neither (if
    // constexpr), and is the code it was.
    //
    // A call (Calls) keeps what its caller stood on — the program, the
    // step after the call, how many dots, frames and kept values it had,
    // its root — and opens the called template with the call's value as
    // its dot and its root ($), as Go's template does; the ret of that
    // template gives all of it back. Nothing of the C++ stack grows with
    // the calls: the frames are the room's, and max_depth bounds them.
    namespace detail {
        namespace {
            template<bool Limited, bool Calls>
            void stencil_walk(const StencilState& first, size_t first_pc, growing_sink& room, const value& data,
                              const value** dots, StencilFrame* frames, value* owned, StencilBudget* budget,
                              [[maybe_unused]] CallRoom* calls, [[maybe_unused]] const StencilResolver* set) {
                // Where the page goes. The reference holds over a growth — the
                // sink is `room`'s own and is moved over the new characters
                // rather than made afresh — so the walk below never has to think
                // about it except where it writes.
                format_sink& out = room.out();

                // The state once: a pointer the walk's calls cannot change
                // (a template's call moves it to the program it runs)
                const StencilState* stp = &first;
                // and the program's tables in locals: a template is not changed
                // by its render, and a field of the state is read back after
                // every call a step makes
                const StencilStep* steps = stp->steps().data();
                size_t n_steps = stp->steps().size();
                const StencilExpr* exprs = stp->exprs().data();
                const char* chars = stp->source.data();   // the source

                // How much room there is, kept here and not asked of `room` at
                // every step. A local the compiler can prove nobody else reaches
                // sits in a register for the whole walk; a field of `room` has to
                // be read back after every call a step makes, because the call
                // might have written it. It is written back into only where the
                // room is added to, which is the one place that changes it.
                size_t cap = room.capacity();
                [[maybe_unused]] uint64_t steps_left = 0;
                if constexpr (Limited) {
                    cap = std::min(cap, budget->max_output);
                    steps_left = budget->max_steps;
                }
                // The plain render of a program with calls: the calls entered,
                // at most the default max_steps; past them the page ends. The
                // depth alone bounds no walk — a template that calls itself
                // twice is 2^256 calls within the depth of 256
                [[maybe_unused]] uint64_t calls_left = stencil_options().max_steps;

                using frame = StencilFrame;

                const value* root = &data;
                const value nothing;

                size_t n_dots = 0;
                size_t n_frames = 0;
                size_t n_owned = 0;
                dots[n_dots++] = root;

                // The row a walk over a mapping stands on: the name under `key`
                // and what it holds under `value`, which is what lets a template
                // read both without a syntax for naming variables. The two
                // fields are written over for every row rather than made afresh,
                // so the mapping is built once for the whole loop.
                auto set_row = [](value& row, const string& key, const value& held) {
                    auto o = ValueReach::object_of(row);
                    o->fields.insert_or_assign(string("key"), value(key));
                    o->fields.insert_or_assign(string("value"), held);
                };

                size_t pc = first_pc;
                while (pc < n_steps) {
                    if constexpr (Limited) {
                        if (steps_left == 0) [[unlikely]] {
                            budget->why = "the render took more steps than max_steps";
                            return;
                        }
                        --steps_left;
                    }
                    const auto& s = steps[pc];
                    switch (s.op) {
                        case StencilOp::text:
                            // Whole, as a literal run of a format pattern is:
                            // most of a page is this step and a byte at a time
                            // would be the whole of what a render costs.
                            //
                            // The asking comes after the writing, as it does for
                            // a value, although this is the one step that knows
                            // its length in advance and could have asked before.
                            // Both were written and alternated and they read the
                            // same, so what is here is the one that asks nothing
                            // of format_sink: the size put has just written,
                            // against a capacity that never leaves its register.
                            //
                            // The hint is not decoration. Without it the
                            // compiler lays the growth out in line and jumps
                            // over it, so the page that fits takes a branch at
                            // every literal run of every row, and that — not the
                            // compare, which the disassembly puts at two
                            // instructions — was the fourteen per cent a page of
                            // ten rows had been paying.
                            out.put(chars + s.a, s.b);
                            if (out.size() > cap) [[unlikely]] {
                                if constexpr (Limited) {
                                    if (out.size() > budget->max_output) {
                                        budget->why = "the page is longer than max_output";
                                        return;
                                    }
                                }
                                // Where this run began: size counts what did not
                                // fit as well as what did, so subtracting the run
                                // gives back the mark without having read one
                                cap = room.take_room(out.size(), out.size() - s.b);
                                if constexpr (Limited) {
                                    cap = std::min(cap, budget->max_output);
                                    ++steps_left;   // the step written again counts once
                                }
                                break;      // more room now; this step goes again
                            }
                            ++pc;
                            break;
                        case StencilOp::write: {
                            size_t mark = out.size();
                            const auto& e = exprs[s.a];
                            std::string_view nested;
                            if (e.has_nested) {
                                nested = std::string_view(chars + e.nested_at, e.nested_size);
                            }
                            if (!e.pipe_size) {
                                // Nothing is made and nothing is copied: the
                                // value is written where it lies
                                const value* v = stencil_resolve(*stp, e, dots[n_dots - 1], root);
                                (v ? *v : nothing).write(out, e.spec, nested);
                            } else {
                                stencil_eval(*stp, e, dots[n_dots - 1], root).write(out, e.spec, nested);
                            }
                            // How long a value is, is not a thing anybody has
                            // until it is written, so this step finds out by
                            // writing and asks afterwards. The one step that did
                            // not fit is written again into room that now holds
                            // it: a path resolved once more and a pipeline run
                            // once more, which is why the contract on a
                            // pipeline's functions is that they are pure. The
                            // page before the mark stands where it was.
                            if (out.size() > cap) [[unlikely]] {
                                if constexpr (Limited) {
                                    if (out.size() > budget->max_output) {
                                        budget->why = "the page is longer than max_output";
                                        return;
                                    }
                                }
                                cap = room.take_room(out.size(), mark);
                                if constexpr (Limited) {
                                    cap = std::min(cap, budget->max_output);
                                    ++steps_left;   // the step written again counts once
                                }
                                break;
                            }
                            ++pc;
                            break;
                        }
                        case StencilOp::escaped: {
                            size_t mark = out.size();
                            const auto& e = exprs[s.a];
                            std::string_view nested;
                            if (e.has_nested) {
                                nested = std::string_view(chars + e.nested_at, e.nested_size);
                            }
                            [[maybe_unused]] size_t room_left = size_t(-1);
                            if constexpr (Limited) {
                                room_left = budget->max_output > out.size() ? budget->max_output - out.size() : 0;
                            }
                            if (!e.pipe_size) {
                                const value* v = stencil_resolve(*stp, e, dots[n_dots - 1], root);
                                if constexpr (Limited) {
                                    StencilEscapeRoom limit(room_left);
                                    stp->escaper(out, v ? *v : nothing, e.spec, nested, s.b);
                                } else {
                                    stp->escaper(out, v ? *v : nothing, e.spec, nested, s.b);
                                }
                            } else if constexpr (Limited) {
                                value made = stencil_eval(*stp, e, dots[n_dots - 1], root);
                                StencilEscapeRoom limit(room_left);
                                stp->escaper(out, made, e.spec, nested, s.b);
                            } else {
                                stp->escaper(out, stencil_eval(*stp, e, dots[n_dots - 1], root), e.spec, nested, s.b);
                            }
                            if (out.size() > cap) [[unlikely]] {
                                if constexpr (Limited) {
                                    if (out.size() > budget->max_output) {
                                        budget->why = "the page is longer than max_output";
                                        return;
                                    }
                                }
                                cap = room.take_room(out.size(), mark);
                                if constexpr (Limited) {
                                    cap = std::min(cap, budget->max_output);
                                    ++steps_left;   // the step written again counts once
                                }
                                break;
                            }
                            ++pc;
                            break;
                        }
                        case StencilOp::extra:
                            out.put(stp->extra.data() + s.a, s.b);
                            if (out.size() > cap) [[unlikely]] {
                                if constexpr (Limited) {
                                    if (out.size() > budget->max_output) {
                                        budget->why = "the page is longer than max_output";
                                        return;
                                    }
                                }
                                cap = room.take_room(out.size(), out.size() - s.b);
                                if constexpr (Limited) {
                                    cap = std::min(cap, budget->max_output);
                                    ++steps_left;   // the step written again counts once
                                }
                                break;
                            }
                            ++pc;
                            break;
                        case StencilOp::nonce: {
                            // An html_stencil's <script> or <style> of its own
                            // text, before its >: the render's nonce, checked
                            // where the render began (only a bounded render has
                            // one)
                            if constexpr (Limited) {
                                if (!budget->nonce.empty()) {
                                    size_t mark = out.size();
                                    out.put(" nonce=\"", 8);
                                    out.put(budget->nonce.data(), budget->nonce.size());
                                    out.put("\"", 1);
                                    if (out.size() > cap) [[unlikely]] {
                                        if (out.size() > budget->max_output) {
                                            budget->why = "the page is longer than max_output";
                                            return;
                                        }
                                        cap = std::min(room.take_room(out.size(), mark), budget->max_output);
                                        ++steps_left;
                                        break;
                                    }
                                }
                            }
                            ++pc;
                            break;
                        }
                        case StencilOp::branch: {
                            // A test of a field with no pipeline looks at the value
                            // where it lies: no copy made and dropped per test
                            const auto& e = exprs[s.a];
                            bool yes;
                            if (!e.pipe_size) {
                                const value* v = stencil_resolve(*stp, e, dots[n_dots - 1], root);
                                yes = v && v->truthy();
                            } else {
                                yes = stencil_eval(*stp, e, dots[n_dots - 1], root).truthy();
                            }
                            pc = yes ? pc + 1 : s.b;
                            break;
                        }
                        case StencilOp::jump:
                            pc = s.b;
                            break;
                        case StencilOp::enter: {
                            value held = stencil_eval(*stp, exprs[s.a], dots[n_dots - 1], root);
                            if (!held.truthy()) {
                                pc = s.b;
                                break;
                            }
                            owned[n_owned++] = std::move(held);
                            dots[n_dots++] = &owned[n_owned - 1];
                            ++pc;
                            break;
                        }
                        case StencilOp::leave:
                            --n_dots;
                            owned[--n_owned] = value();
                            ++pc;
                            break;
                        case StencilOp::loop: {
                            size_t mark = n_owned;
                            // Kept, and not merely looked at: the elements are
                            // reached by pointer for the whole of the loop, and
                            // what holds them has to be alive that long
                            owned[n_owned++] = stencil_eval(*stp, exprs[s.a], dots[n_dots - 1], root);
                            const value& over = owned[n_owned - 1];
                            if (!over.size()) {
                                owned[--n_owned] = value();
                                pc = s.b;
                                break;
                            }
                            frame f;
                            f.mark = mark;
                            if (over.kind() == value_kind::list) {
                                // Straight at the elements: a walk over a list
                                // copies none of them
                                f.items = ValueReach::list_of(over);
                                f.index = 0;
                                dots[n_dots++] = &f.items->items[0];
                            } else {
                                f.fields = ValueReach::object_of(over);
                                f.it = f.fields->fields.begin();
                                owned[n_owned++] = object();
                                set_row(owned[n_owned - 1], f.it->first, f.it->second);
                                dots[n_dots++] = &owned[n_owned - 1];
                            }
                            frames[n_frames++] = f;
                            ++pc;
                            break;
                        }
                        case StencilOp::repeat: {
                            frame& f = frames[n_frames - 1];
                            bool more = false;
                            if (f.items) {
                                ++f.index;
                                if (f.index < f.items->items.size()) {
                                    dots[n_dots - 1] = &f.items->items[f.index];
                                    more = true;
                                }
                            } else {
                                ++f.it;
                                if (f.it != f.fields->fields.end()) {
                                    set_row(owned[n_owned - 1], f.it->first, f.it->second);
                                    more = true;
                                }
                            }
                            if (more) {
                                pc = s.b;
                                break;
                            }
                            --n_dots;
                            while (n_owned > f.mark) {
                                owned[--n_owned] = value();
                            }
                            --n_frames;
                            ++pc;
                            break;
                        }
                        case StencilOp::call: {
                            if constexpr (!Calls) {
                                ++pc;   // never in a program without templates
                                break;
                            } else {
                                // The template the call leads to: linked where
                                // the source was read, or in a set the entry's
                                // own define of the name first
                                const StencilState* to = stp;
                                uint32_t routine = stp->links->calls[s.b].target;
                                if (set && !set->resolve(set->self, *stp, s.b, to, routine)) {
                                    if constexpr (Limited) {
                                        budget->why = "a template called that the rendered file cannot reach";
                                        return;
                                    } else {
                                        ++pc;
                                        break;
                                    }
                                }
                                const size_t max_depth = Limited ? budget->max_depth : stencil_options().max_depth;
                                if (calls->back.size() >= max_depth) [[unlikely]] {
                                    if constexpr (Limited) {
                                        budget->why = "templates called inside one another deeper than max_depth";
                                        return;
                                    } else {
                                        ++pc;   // past the default depth: the call writes nothing
                                        break;
                                    }
                                }
                                if constexpr (!Limited) {
                                    if (calls_left == 0) [[unlikely]] {
                                        return;   // past the default max_steps calls: the page ends here
                                    }
                                    --calls_left;
                                }
                                value arg = s.a == NoExpr ? value()
                                                          : stencil_eval(*stp, exprs[s.a], dots[n_dots - 1], root);
                                const StencilRoutine& r = to->links->routines[routine];
                                // Room for the called template's blocks, on top of
                                // what stands: grown, the dots (and roots) that
                                // pointed into the kept values move with them
                                const size_t need_dots = n_dots + r.depth + 2;
                                const size_t need_frames = n_frames + r.depth + 1;
                                const size_t need_owned = n_owned + 2 * size_t(r.depth) + 3;
                                if (need_dots > calls->dots.size()) {
                                    // the room's bound, from the program's size (DESIGN 946),
                                    // tested where the room grows: below it the room never
                                    // passes the bound (grown at most to it, and its first
                                    // size, a routine's depth, is under it), so a call that
                                    // fits what stands pays nothing for it. Counted in dots,
                                    // which every open block pushes (a range's and a with's
                                    // alike) and every call: the frames are no more, the
                                    // owned values at most two a dot. A call past it refused
                                    // as a call past max_depth
                                    if (need_dots > calls->max_open) [[unlikely]] {
                                        if constexpr (Limited) {
                                            budget->why = "templates called inside one another holding more open "
                                                          "blocks than 4 a step of the program and 8192";
                                            return;
                                        } else {
                                            ++pc;   // past the room: the call writes nothing
                                            break;
                                        }
                                    }
                                    calls->dots.resize(std::min(std::max(need_dots, 2 * calls->dots.size()),
                                                                calls->max_open));
                                    dots = calls->dots.data();
                                }
                                if (need_frames > calls->frames.size()) {
                                    calls->frames.resize(std::min(std::max(need_frames, 2 * calls->frames.size()),
                                                                  calls->max_open));
                                    frames = calls->frames.data();
                                }
                                if (need_owned > calls->owned.size()) {
                                    const value* old_first = calls->owned.data();
                                    const value* old_end = old_first + calls->owned.size();
                                    calls->owned.resize(std::min(std::max(need_owned, 2 * calls->owned.size()),
                                                                 2 * calls->max_open));
                                    owned = calls->owned.data();
                                    auto moved = [&](const value* p) {
                                        return p >= old_first && p < old_end ? owned + (p - old_first) : p;
                                    };
                                    for (size_t k = 0; k < n_dots; ++k) {
                                        dots[k] = moved(dots[k]);
                                    }
                                    for (auto& b : calls->back) {
                                        b.root = moved(b.root);
                                    }
                                    root = moved(root);
                                }
                                calls->back.push_back({stp, pc + 1, n_dots, n_frames, n_owned, root});
                                owned[n_owned++] = std::move(arg);
                                root = &owned[n_owned - 1];
                                dots[n_dots++] = root;
                                stp = to;
                                steps = stp->steps().data();
                                n_steps = stp->steps().size();
                                exprs = stp->exprs().data();
                                chars = stp->source.data();
                                pc = r.begin;
                                break;
                            }
                        }
                        case StencilOp::ret: {
                            if constexpr (!Calls) {
                                ++pc;
                                break;
                            } else {
                                if (calls->back.empty()) {
                                    return;   // the end of the template the render began with
                                }
                                const CallRoom::Back b = calls->back.back();
                                calls->back.pop_back();
                                while (n_owned > b.n_owned) {
                                    owned[--n_owned] = value();
                                }
                                n_dots = b.n_dots;
                                n_frames = b.n_frames;
                                root = b.root;
                                stp = b.st;
                                steps = stp->steps().data();
                                n_steps = stp->steps().size();
                                exprs = stp->exprs().data();
                                chars = stp->source.data();
                                pc = b.pc;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    size_t stencil::render_to(span<char> buffer, const value& data) const {
        growing_sink out(growing_sink::lent, buffer.data(), buffer.size());
        detail::stencil_render<false>(*_s, 0, out, data, nullptr, nullptr);
        return out.size();
    }

    string stencil::render(const value& data) const {
        // The room a short page takes is on the stack, so a line of text
        // with two values in it is written once and allocates only for
        // the string it hands back.
        //
        // A longer one grows that room rather than being written twice,
        // which is where a page parts company with a format pattern. A
        // pattern's second pass is to_chars and memcpy and is cheaper
        // than the copying a doubling buffer does, and format() still
        // takes that road for exactly that reason. A page's second pass
        // is the whole walk again: every branch tested again, every row
        // of every loop again, every upper() and escape_html() again.
        // So the walk asks growing_sink after each step whether that
        // step ran off the end, and when it did it writes that one step
        // over into room twice the size — never the page.
        //
        // Measured over benchmarks/txt/stencil.cpp, which keeps both
        // roads so the comparison can be made again — its `sgcl` variant
        // against its `twopass` one, best of three alternated runs, a
        // page of rows with an if in each. A page of 1137 characters
        // 2355 ns against 4559, of 9879 characters 19.9 us against 40.6,
        // of 98709 characters 193.6 us against 401.9: half, at every
        // size, because the second walk was the whole of the cost and
        // the copying a doubling buffer does is next to none of it.
        //
        // The page that fits the stack room does ask, at every step that
        // writes, and what that asking costs is a round of its own. It
        // is not the compare, which is two instructions: it is that a
        // test whose other side calls is laid out with the common case
        // jumping over the call, so a page of ten rows took a branch at
        // every literal run and paid fourteen per cent for it. With the
        // test marked unlikely the page that fits falls straight
        // through, and against the commit before the room could grow at
        // all — two binaries alternated in one window, best of three —
        // every row is level: empty 28.9 against 28.7, simple 51.2
        // against 51.9, five 178.5 against 178.1, branch 57.1 against
        // 55.9, rows 521.8 against 526.2, render_to 502.5 against 506.8.
        // A hundred rows, where the page no longer fits, 5.1 us against
        // 10.1: the half stands and the rest of the range costs nothing.
        char room[1024];
        growing_sink out(room, sizeof room);
        detail::stencil_render<false>(*_s, 0, out, data, nullptr, nullptr);
        return out.text();
    }
}

namespace sgcl::inline v1::txt {
    size_t stencil::steps() const noexcept {
        return _s->n_steps;
    }

    auto stencil::source() const noexcept -> const string& {
        return _s->source;
    }
}

namespace sgcl::inline v1::txt::detail {
    expected<stencil, stencil_error> StencilParser::parse(const string& kept, std::string_view bytes,
                                                          const stencil_functions& table) {
        return StencilReader::parse(kept, bytes, table);
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        ValueObject::ValueObject(std::initializer_list<pair<string, value>> il) noexcept {
            for (auto& f : il) {
                fields.insert_or_assign(f.first, f.second);
            }
        }
    }

    void value::write(format_sink& out, const format_spec& spec,
                             std::string_view nested) const noexcept {
        switch (kind()) {
            case value_kind::none:
                // Nothing, and not the word "none": a template writing a
                // name the data does not carry should leave a hole in
                // the page and not a word the reader has to wonder at.
                // The field is still filled, so a column stays a column.
                detail::write_as(out, std::string_view{}, spec, nested);
                return;
            case value_kind::boolean:
                detail::write_as(out, *get_if<bool>(&_held), spec, nested);
                return;
            case value_kind::integer: {
                long long n = *get_if<long long>(&_held);
                if (spec.type == 'c') {
                    // A code point here and not a byte, which is the one
                    // place a template parts company with a pattern and
                    // has to. {:c} of format.h narrows to a char, and
                    // over a number no char holds it throws — the value
                    // being what is wrong, not the pattern, and a
                    // pattern's caller is there to catch it. A template
                    // has no such caller: the number comes from the data
                    // and the letter from a file somebody edited, so the
                    // page would be lost to a pair of inputs that never
                    // met until it was rendered. And narrowing is wrong
                    // here besides — this module's text is UTF-8 and
                    // value(char) is refused for that very reason, so
                    // {:c} of 233 must be é and not the byte 0xE9, which
                    // is not a character at all.
                    //
                    // So the number is a code point, written as the
                    // bytes it takes, and a number that is no code point
                    // — negative, past U+10FFFF, or one of the surrogates
                    // — drops the letter and keeps the field, which is
                    // what every other specification a value will not
                    // take already does above.
                    if (n >= 0 && n <= 0x10FFFF && (n < 0xD800 || n > 0xDFFF)) {
                        detail::write_as(out, char32_t(n), spec, nested);
                        return;
                    }
                    format_spec plain = spec;
                    plain.type = 0;
                    detail::write_as(out, n, plain, nested);
                    return;
                }
                detail::write_as(out, n, spec, nested);
                return;
            }
            case value_kind::real:
                detail::write_as(out, *get_if<double>(&_held), spec, nested);
                return;
            case value_kind::text:
                detail::write_as(out, get_if<string>(&_held)->as_string_view(), spec, nested);
                return;
            case value_kind::list: {
                auto l = get_if<tracked_ptr<detail::ValueList>>(&_held);
                if (*l) {
                    // A value may be put inside itself, and then this
                    // would not come back: the step counts the levels
                    // and the ellipsis is what stands where the walk
                    // was stopped
                    detail::ValueStep step(l->get());
                    if (!step) {
                        detail::write_as(out, std::string_view("..."), spec, nested);
                        return;
                    }
                    detail::write_as(out, (*l)->items, spec, nested);
                }
                return;
            }
            case value_kind::object: {
                auto o = get_if<tracked_ptr<detail::ValueObject>>(&_held);
                if (*o) {
                    detail::ValueStep step(o->get());
                    if (!step) {
                        detail::write_as(out, std::string_view("..."), spec, nested);
                        return;
                    }
                    detail::write_as(out, (*o)->fields, spec, nested);
                }
                return;
            }
        }
    }

    string value::to_string() const {
        if (auto s = get_if<string>(&_held)) {
            return *s;                          // the characters as they are, no quotes
        }
        if (is_none()) {
            return string();
        }
        char room[256];
        format_spec spec;
        format_sink out(room, sizeof room);
        write(out, spec);
        if (out.size() <= sizeof room) {
            return string(room, out.size());
        }
        return detail::write_counted(out.size(), [&](format_sink& again) {   // the second pass in place
            write(again, spec);
        });
    }

    const stencil_functions& stencil_functions::builtin() noexcept {
        // Managed, and held by a root that may live in a global: the
        // table holds tracked pointers — every function is one — and a
        // tracked pointer must live on the stack or inside a managed
        // object, which a function-local static is neither. root_ptr is
        // what the library has for exactly this, and the table is made
        // once for the whole program.
        static root_ptr<stencil_functions> table = make_tracked<stencil_functions>();
        return *table;
    }
}

namespace sgcl::inline v1::txt {
    expected<stencil, stencil_error> stencil::parse(const string& source) noexcept {
        return parse(source, stencil_functions::builtin());
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        namespace {
            using namespace sgcl::detail;

            // The walk over a value of the program (DESIGN 1522). The
            // program's own code runs inside it — a getter, a value form, a
            // representation, a text form, a describe run object by object,
            // a key's text — and may change what holds the place the walk
            // stands in: a vector growing or shifting the element being read,
            // an optional emptied, a variant given another alternative. The
            // walk notes, for each element it is inside, where its holder
            // kept it (Open), counts the calls of the program's code it makes
            // (ran) and, before it reads a place again after one ran, checks
            // that every holder on the way still keeps it there, the
            // outermost first; one that does not is the program's mistake,
            // and the walk throws logic_error without reading the place
            // (DESIGN 1514). A vector's, a deque's or a fixed array's
            // elements are read by index, the count read again at each; a
            // map of the library's nodes whose values or keys run the
            // program's code with each entry's node held (viewed_held_map,
            // DESIGN 1511), the entry being read asked whether its node is
            // still linked; a list's, a set's or another map's inside the
            // container's own iteration, which is left (false) before it
            // steps on when a holder above moved
            struct Open {
                enum Kind : uint8_t { Element, Optional, Variant, Node };
                const void* holder;      // the container, the optional, the variant
                const ValueOps* ops;
                const void* data;        // Element: its first element; Optional: its value; Node: the node, held by the walk
                size_t count;            // Element: its count; Variant: the alternative's index
                Kind kind;
            };

            [[noreturn]] SGCL_NOINLINE void changed() {
                throw std::logic_error("sgcl::txt::stencil: the program's code changed the value while it was walked (a container, an "
                                       "optional or a variant holding the element being read)");
            }

            // Whether a map's key's text is the program's code: any key but a
            // string, an integer or a truth (a type with to_text, one with
            // to_json too: core makes its text through the type)
            SGCL_INLINE_HOT bool key_runs_code(const ValueOps* k) noexcept {
                switch (k->kind) {
                    case ValueKind::string:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::boolean:
                        return false;
                    default:
                        return true;
                }
            }

            // A map's key whose text the walk makes itself from the key's
            // place (viewed_held_map): a string's characters, an integer's
            // and a truth's text, a text type's to_text; a type with a JSON
            // form has its text from core alone
            SGCL_INLINE_HOT bool held_key(const ValueOps* k) noexcept {
                switch (k->kind) {
                    case ValueKind::string:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::boolean:
                    case ValueKind::text:
                        return true;
                    default:
                        return false;
                }
            }

            // A contiguous container's first element (nullptr: it is empty)
            SGCL_INLINE_HOT const void* first_element(const void* p, const ValueOps* ops) {
                if (!ops->count(p)) {
                    return nullptr;
                }
                const ValueOps* eo = nullptr;
                return ops->element_of(p, 0, &eo);
            }

            // A map's first value in its own order (nullptr: it is empty);
            // asked only where its key's text runs none of the program's code
            SGCL_INLINE_HOT const void* first_value(const void* p, const ValueOps* ops) {
                const void* one = nullptr;
                ops->for_each_entry(p, &one, [](void* c, std::string_view, const void* v) {
                    *static_cast<const void**>(c) = v;
                    return false;
                }, false);
                return one;
            }

            // A record (or a scalar's representations) on the way down to
            // the value being made, or a place a getter gave on the way (the
            // re-review of package 1522, R11): its place and type, and the
            // mapping being made for it. A record reached again on the way
            // down (through a pointer, a getter's reference) is that mapping,
            // so that the value is put inside itself and written "..." where
            // the ring closes, the work linear in what is written: two ways
            // back at every level were 2^64 paths to the depth of 64. A
            // getter's place stands for the value walked from its copy; its
            // mapping is the record that value is (through optionals and
            // pointers, at the getter's depth), and a place reached again
            // whose value is no record is nothing there
            struct Seen {
                const void* p;
                const ValueOps* ops;
                object* out;
                const Seen* up;
            };

            struct Walk {
                ViewSet& views;
                FieldFrames& frames;
                uint64_t ran = 0;                // the calls of the program's code so far
                SmallVector<Open, 16> open;      // the elements the walk is inside, the outermost first
                const Seen* path = nullptr;      // the records and getters' places on the way down, the innermost first
                Seen* claim = nullptr;           // a getter's place whose value is being made, at claim_depth
                int claim_depth = -1;
                // The entries of the maps being walked held (viewed_held_map):
                // a map's appended at the end and cut back when it ends, the
                // maps below an entry after it; a node's word in words (a
                // library vector on the walk's frame), a key's text copied
                // into texts at the gathering (the node holds its key, not the
                // characters the key had then). 40 B, a word and the key's
                // text an entry
                struct HeldEntry {
                    const void* key;
                    const void* value;           // null: erased before its key's text was made
                    uint64_t at;                 // its key's text in texts
                    uint64_t size;
                    uint32_t hold;               // its node's word in words
                };
                std::vector<HeldEntry> held;     // plain: one render's working memory, cut back as each map ends
                vector<tracked_ptr<const void>> words;
                std::string texts;               // plain: the same, the keys' texts

                std::string_view text_of(const HeldEntry& h) const noexcept {
                    return std::string_view(texts.data() + h.at, h.size);
                }

                // Whether a held entry's key is still the one its text was
                // made from: read again from the key's place, which runs no
                // code of the program for a string, an integer or a truth; a
                // text type's key is not read again (its to_text is the
                // program's code)
                bool key_as_gathered(const ValueOps* ko, const HeldEntry& h) const {
                    switch (ko->kind) {
                        case ValueKind::string:
                            return ko->count(h.key) == h.size &&
                                   std::string_view(reinterpret_cast<const char*>(ko->byte_data(h.key)), h.size) == text_of(h);   // rules-lint: ok P6: read only after held_in answered true, its node held by the walk's word; a string key's byte_data and count run no code of the program
                        case ValueKind::signed_integer:
                        case ValueKind::unsigned_integer: {
                            char buf[24];
                            return std::string_view(buf, ko->number_text(h.key, buf)) == text_of(h);
                        }
                        case ValueKind::boolean:
                            return std::string_view(ko->get_bool(h.key) ? "true" : "false") == text_of(h);
                        default:
                            return true;
                    }
                }

                // The net of the walk (DESIGN 1625): a level that goes
                // deeper (a container, a record, an optional, a pointer, a
                // variant, a view's representations) where the stack the
                // thread has left is under the library's reserve
                // (src/core/detail/stack_guard.h) is cut as one past 64
                // levels is. The thread's bounds are read once a walk, at
                // its first look (stack_low() reads three of the thread's
                // words at every level); floor is 1 where they are unknown
                // or the frame lies outside them, which never cuts
                uintptr_t floor = 0;

                SGCL_INLINE_HOT bool low() noexcept {
                    if (!floor) [[unlikely]] {
                        floor = net_floor();
                    }
                    return sgcl::detail::stack_here() < floor;
                }

                // The lowest frame address at which a level may still go
                // deeper: the thread's floor and the library's reserve.
                // Out of line: the thread's words read once a walk
                SGCL_NOINLINE static uintptr_t net_floor() noexcept {
                    const size_t left = sgcl::detail::stack_left();
                    return left == SIZE_MAX ? 1 : sgcl::detail::stack_here() - left + sgcl::detail::StackReserve;
                }

                // The record or place on the way that p of ops is; null: none
                SGCL_INLINE_HOT const Seen* seen(const void* p, const ValueOps* o) const noexcept {
                    for (const Seen* s = path; s; s = s->up) {
                        if (s->p == p && s->ops == o) {
                            return s;
                        }
                    }
                    return nullptr;
                }

                // A record's mapping, made at depth: the getter's place whose
                // value it is takes it
                SGCL_INLINE_HOT void claimed(int depth, object* out) noexcept {
                    if (claim && claim_depth == depth) [[unlikely]] {
                        claim->out = out;
                        claim = nullptr;
                    }
                }

                // Whether every holder on the way still keeps its element
                // where it was (the program's container observers read,
                // assumed to change nothing)
                SGCL_NOINLINE bool intact() const {
                    for (const Open& o : open) {
                        switch (o.kind) {
                            case Open::Element: {
                                const ValueOps* eo = nullptr;
                                if (o.ops->count(o.holder) != o.count || o.ops->element_of(o.holder, 0, &eo) != o.data) {   // rules-lint: ok P6: the check itself: the holders on the way read outer first, each only after the one above it was found where it was
                                    return false;
                                }
                                break;
                            }
                            case Open::Optional:
                                if (!o.ops->has_value(o.holder) || o.ops->value(o.holder) != o.data) {
                                    return false;
                                }
                                break;
                            case Open::Variant:
                                if (o.ops->index(o.holder) != o.count) {
                                    return false;
                                }
                                break;
                            case Open::Node:
                                if (!o.ops->held_in(o.holder, o.data)) {
                                    return false;
                                }
                                break;
                        }
                    }
                    return true;
                }

                // Before a place noted at mark is read: checked when the
                // program's code ran since
                SGCL_INLINE_HOT void sure(uint64_t& mark) {
                    if (ran != mark) [[unlikely]] {
                        if (!intact()) {
                            changed();
                        }
                        mark = ran;
                    }
                }

                // Whether reading a value of ops runs none of the program's
                // code: a number, a truth, a string of the library's or an
                // enum with no view in force for its type
                SGCL_INLINE_HOT bool plain(const ValueOps* o) const noexcept {
                    switch (o->kind) {
                        case ValueKind::boolean:
                        case ValueKind::signed_integer:
                        case ValueKind::unsigned_integer:
                        case ValueKind::floating:
                        case ValueKind::string:
                        case ValueKind::enumeration:
                            return views.empty() || !views.find(o);
                        default:
                            return false;
                    }
                }

                // A value below the walk's place: the program's code it may
                // run counted, so that the place is checked before it is read
                // again; the mark the value's own walk starts from
                SGCL_INLINE_HOT uint64_t below(const ValueOps* o) noexcept {
                    if (!plain(o)) {
                        ++ran;
                    }
                    return ran;
                }

                // Whether a getter's value runs the program's code (not
                // plain): walked by viewed_got, which looks at the place the
                // getter gave first
                SGCL_INLINE_HOT bool got_code(const ValueOps* o) const noexcept {
                    return o && !plain(o);
                }

                // Whether values of in that are not plain still run none of
                // the program's code while they are walked: a described type
                // described once (no describe object by object), walked by
                // its entries (a table, no value form), whose every entry is
                // read by its place (no getter) and holds a plain value, the
                // records of plain fields; one value's table answers for all
                // of its type (the type's, made once), asked once a container
                SGCL_NOINLINE bool flat(const void* one, const ValueOps* in) {
                    if (!one || in->kind != ValueKind::record || in->per_object) {
                        return false;
                    }
                    const MapperTable* t = record_table(one, in, views, frames, 0);
                    if (!t || writes_value_form(*t)) {
                        return false;   // its text, or a value form: the program's conversion
                    }
                    for (const MapperEntry& f : *t) {
                        if (f.flags & NoGet) {
                            continue;
                        }
                        if (f.flags & GetsThrough) {
                            return false;
                        }
                        ViewScope scope(views, *t, f);
                        if (!plain(f.ops)) {
                            return false;
                        }
                    }
                    return true;
                }
            };

            // A record or a getter's place on the way, for the scope; a
            // getter's place claims the record its value is made as, at the
            // depth of the getter's value (claim_depth; -1: none)
            class OnTheWay {
            public:
                SGCL_INLINE_HOT OnTheWay(Walk& w, Seen& s, int claim_depth = -1) noexcept
                : _w(w)
                , _claim(w.claim)
                , _claim_depth(w.claim_depth) {
                    w.path = &s;
                    if (claim_depth >= 0) {
                        w.claim = &s;
                        w.claim_depth = claim_depth;
                    }
                }

                OnTheWay(const OnTheWay&) = delete;
                OnTheWay& operator=(const OnTheWay&) = delete;

                SGCL_INLINE_HOT ~OnTheWay() {
                    _w.path = _w.path->up;
                    _w.claim = _claim;
                    _w.claim_depth = _claim_depth;
                }

            private:
                Walk& _w;
                Seen* _claim;
                int _claim_depth;
            };

            // Whether a place a getter's callback is given lies in the frames
            // of the getter's call: below the stack pointer the caller read
            // before it and above the callback's own (the stack grows down on
            // every target; a local on a sanitizer's fake stack is read as a
            // place the program keeps, which costs a copy and changes nothing
            // made)
            SGCL_INLINE_HOT bool getter_made(const void* v, uintptr_t outer) noexcept {
                const uintptr_t here = os::stack_pointer();
                return uintptr_t(v) > here && uintptr_t(v) < outer;
            }

            // An element the walk is inside, for the scope
            class Inside {
            public:
                SGCL_INLINE_HOT Inside(Walk& w, const Open& o) : _w(w) {
                    w.open.push_back(o);
                }

                Inside(const Inside&) = delete;
                Inside& operator=(const Inside&) = delete;

                SGCL_INLINE_HOT ~Inside() {
                    _w.open.resize(_w.open.size() - 1);
                }

            private:
                Walk& _w;
            };

            value viewed(Walk& w, const void* p, const ValueOps* ops, uint64_t mark, const MapperTable* t, const MapperEntry* e, int depth);
            value viewed_held_map(Walk& w, const void* p, const ValueOps* ops, int depth);
            value viewed_record(Walk& w, const void* p, const ValueOps* ops, uint64_t mark, int depth);
            value viewed_representations(Walk& w, const MapperTable& view, const void* p, const ValueOps* ops, uint64_t mark, int depth);

            // A getter's value that runs the program's code (D1 and the
            // re-review's R11 of package 1522), call(emit) calling the getter:
            //   - a value the getter made (a local of its call) is walked
            //     where it lies, inside the call, alive for the walk;
            //   - a place on the way is the mapping made for it (or nothing:
            //     a place whose value is no record), nothing copied;
            //   - any other place the program keeps is put on the way and its
            //     value walked from a copy in a managed object the walk holds
            //     (MapperAccessor::hold, the getter called a second time, on
            //     the record looked at first), which nothing of the program
            //     reaches; a getter may return a reference to a place below a
            //     holder the walk never stood in (an element of a vector
            //     member, an optional member's value), which that code may
            //     change; where the value cannot be copied, the place itself
            //     (the stated limit: core's mark of a getter that returns a
            //     reference would lift it, package 1511).
            // Out of line: a tracked_ptr in viewed's own frame would cost
            // every record its construction and destruction, a getter or not
            template<class Call>
            SGCL_NOINLINE value viewed_got(Walk& w, const MapperAccessor& a, const void* p, const MapperTable* t, const MapperEntry* e, uint64_t from,
                                           int depth, Call&& call) {
                value out;
                const uintptr_t outer = os::stack_pointer();
                auto emit = [&](const void* x, const ValueOps* o) -> bool {
                    if (getter_made(x, outer)) {
                        // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        out = viewed(w, x, o, from, t, e, depth + 1);
                        return true;
                    }
                    if (const Seen* s = w.seen(x, o)) {
                        out = s->out ? value(*s->out) : value();
                        return true;
                    }
                    Seen place{x, o, nullptr, w.path};
                    const OnTheWay on(w, place, depth + 1);
                    if (!a.hold) {
                        // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        out = viewed(w, x, o, from, t, e, depth + 1);
                        return true;
                    }
                    uint64_t m = from;
                    w.sure(m);   // the getter ran: the record it is called on again looked at first
                    const tracked_ptr<const void> h = a.hold(a.get_fn, p);
                    ++w.ran;   // the getter's second value let go of in the copy: its destructor may be the program's code
                    // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                    out = viewed(w, h.get(), o, w.ran, t, e, depth + 1);
                    return true;
                };
                call(emit);
                return out;
            }

            // A record of the program (R11: on the way down while its
            // entries are walked, a record met again there the mapping made
            // for it): out of line, so that viewed's own frame, which every
            // element of a container passes through, keeps none of its state
            SGCL_NOINLINE value viewed_record(Walk& w, const void* p, const ValueOps* ops, uint64_t mark, int depth) {
                // a record on the way down: the mapping being made
                // for it, the value put inside itself (R11)
                if (const Seen* s = w.seen(p, ops)) [[unlikely]] {
                    return s->out ? value(*s->out) : value();
                }
                // a type described object by object: its list on the
                // heap, one a depth; its describe is the program's code
                if (ops->per_object) {
                    ++w.ran;
                }
                const MapperTable* table = record_table(p, ops, w.views, w.frames, uint32_t(depth));
                w.sure(mark);
                if (!table || writes_value_form(*table)) {
                    std::string text;
                    value_text(p, ops, nullptr, nullptr, text, true, table);
                    return value(string(std::string_view(text)));
                }
                object out;
                Seen self{p, ops, &out, w.path};
                const OnTheWay on(w, self);
                w.claimed(depth, &out);
                for (const MapperEntry& f : *table) {
                    if (f.flags & NoGet) {
                        continue;
                    }
                    ViewScope scope(w.views, *table, f);
                    w.sure(mark);
                    const uint64_t from = mark;
                    if (f.flags & GetsThrough) {
                        ++w.ran;   // its getter
                        if (w.got_code(f.ops)) {
                            // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            out.set(string(f.name), viewed_got(w, table->accessors[f.accessor - 1], p, table, &f, from, depth, [&](auto& emit) {
                                emit_entry(*table, f, p, emit);
                            }));
                            ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                            continue;
                        }
                    }
                    // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                    auto emit = [&](const void* x, const ValueOps* o) -> bool {
                        const uint64_t m = (f.flags & GetsThrough) ? from : w.below(o);
                        // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        out.set(string(f.name), viewed(w, x, o, m, table, &f, depth + 1));
                        return true;
                    };
                    emit_entry(*table, f, p, emit);
                    if (f.flags & GetsThrough) {
                        ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                    }
                }
                return out;
            }

            // A scalar's representations through its view v: a mapping of
            // them, on the way as a record is; out of line as viewed_record
            SGCL_NOINLINE value viewed_representations(Walk& w, const MapperTable& view, const void* p, const ValueOps* ops, uint64_t mark, int depth) {
                const MapperTable* v = &view;
                // a scalar's representations: a mapping of them, on
                // the way as a record is
                if (const Seen* s = w.seen(p, ops)) [[unlikely]] {
                    return s->out ? value(*s->out) : value();
                }
                ViewScope plain(w.views, ops);
                object out;
                Seen self{p, ops, &out, w.path};
                const OnTheWay on(w, self);
                w.claimed(depth, &out);
                for (const MapperEntry& f : *v) {
                    if (f.flags & NoGet) {
                        continue;
                    }
                    w.sure(mark);
                    const uint64_t from = mark;
                    if (f.flags & GetsThrough) {
                        ++w.ran;   // its getter
                        if (w.got_code(f.ops)) {
                            // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            out.set(string(f.name), viewed_got(w, v->accessors[f.accessor - 1], p, v, &f, from, depth, [&](auto& emit) {
                                emit_entry(*v, f, p, emit);
                            }));
                            ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                            continue;
                        }
                    }
                    // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                    auto emit = [&](const void* x, const ValueOps* o) -> bool {
                        const uint64_t m = (f.flags & GetsThrough) ? from : w.below(o);
                        // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        out.set(string(f.name), viewed(w, x, o, m, v, &f, depth + 1));
                        return true;
                    };
                    emit_entry(*v, f, p, emit);
                    if (f.flags & GetsThrough) {
                        ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                    }
                }
                return out;
            }

            // mark: the count of the program's code at which p was found
            value viewed(Walk& w, const void* p, const ValueOps* ops, uint64_t mark, const MapperTable* t, const MapperEntry* e, int depth) {
                if (depth > 64) {
                    return value();
                }
                // the net (Walk::low): a level that goes deeper, below the
                // outermost one (its frames are the call's own); a number, a
                // truth or a text is written where it lies, and asks only
                // where a view gives it representations (below)
                if (depth > 0 && ops->kind > ValueKind::enumeration && w.low()) [[unlikely]] {
                    return value();
                }
                w.sure(mark);
                // an optional's or a pointer's value: the optional noted (the
                // program's code below may empty it); a pointer's object stays
                // named by the walk's frames below, on the stack the collector
                // scans (a getter that lets go of it and collects found it
                // alive: StencilKeptPlaces.APointedObjectStaysWhileWalked)
                if (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                    if (!ops->has_value(p)) {
                        return value();
                    }
                    const void* x = ops->value(p);
                    if (ops->kind == ValueKind::pointer) {
                        // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        return viewed(w, x, ops->inner(), mark, t, e, depth);
                    }
                    Inside in(w, Open{p, ops, x, 0, Open::Optional});
                    // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                    return viewed(w, x, ops->inner(), mark, t, e, depth);
                }
                if (!w.views.empty() && ops->kind != ValueKind::record) [[unlikely]] {
                    if (const MapperTable* v = w.views.find(ops)) {
                        if (depth > 0 && w.low()) [[unlikely]] {
                            return value();   // the net, as at the entry
                        }
                        if (v->value_form && v->value_form->get && !v->count) {
                            ViewScope plain(w.views, ops);
                            value out;
                            ++w.ran;   // the value form's getter
                            if (w.got_code(v->value_form->value_ops)) {
                                // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                                out = viewed_got(w, *v->value_form, p, nullptr, nullptr, mark, depth, [&](auto& emit) {
                                    emit_value_form(*v->value_form, p, emit);
                                });
                                ++w.ran;   // the getter's value let go of: its destructor may be the program's code
                                return out;
                            }
                            // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            auto emit = [&](const void* x, const ValueOps* o) -> bool {
                                // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                                out = viewed(w, x, o, mark, nullptr, nullptr, depth + 1);
                                return true;
                            };
                            emit_value_form(*v->value_form, p, emit);
                            return out;
                        }
                        if (v->count) {
                            // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            return viewed_representations(w, *v, p, ops, mark, depth);
                        }
                    }
                }
                switch (ops->kind) {
                    case ValueKind::boolean:
                        return value(ops->get_bool(p));
                    case ValueKind::signed_integer:
                        return value(static_cast<long long>(ops->get_int(p)));
                    case ValueKind::unsigned_integer:
                        return value(static_cast<unsigned long long>(ops->get_uint(p)));
                    case ValueKind::floating:
                        return value(ops->get_double(p));
                    case ValueKind::string:
                    case ValueKind::text:
                        return value(ops->get_text(p));
                    case ValueKind::enumeration:
                        if (t && e && e->names_count) {
                            const int64_t i = ops->get_int(p);
                            if (i >= 0 && uint64_t(i) < e->names_count) {
                                return value(string(FieldAccess::name(*t, *e, size_t(i))));
                            }
                        }
                        return value(static_cast<long long>(ops->get_int(p)));
                    case ValueKind::sequence:
                    case ValueKind::fixed:
                    case ValueKind::set: {
                        vector<value> items;
                        const ValueOps* in = ops->inner();
                        if (w.plain(in) || (ops->element_of && in->kind == ValueKind::record && w.flat(first_element(p, ops), in))) {
                            // elements that run none of the program's code (plain
                            // values, records of plain fields): the container's
                            // own iteration, nothing runs inside it
                            struct Ctx {
                                Walk* w;
                                vector<value>* items;
                                const ValueOps* in;
                                const MapperTable* t;
                                const MapperEntry* e;
                                uint64_t mark;
                                int depth;
                            } ctx{&w, &items, in, t, e, mark, depth};
                            // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            ops->for_each(p, &ctx, [](void* c, const void* x) {
                                auto* k = static_cast<Ctx*>(c);
                                // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                                k->items->push_back(viewed(*k->w, x, k->in, k->mark, k->t, k->e, k->depth + 1));
                                return true;
                            });
                            return list(items);
                        }
                        if (ops->element_of) {
                            // by index, the count read again at each element,
                            // the element noted while its walk runs
                            for (size_t i = 0;; ++i) {
                                w.sure(mark);
                                const size_t n = ops->count(p);
                                if (i >= n) {
                                    break;
                                }
                                const ValueOps* eo = nullptr;
                                const void* first = ops->element_of(p, 0, &eo);
                                const void* x = i ? ops->element_of(p, i, &eo) : first;
                                Inside inside(w, Open{p, ops, first, n, Open::Element});
                                const uint64_t m = w.below(eo);
                                // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                                items.push_back(viewed(w, x, eo, m, t, e, depth + 1));
                            }
                            return list(items);
                        }
                        // a list's, a set's: inside its own iteration, left
                        // before it steps on when a holder above moved or a
                        // hashed set's count changed (as a hashed map's below)
                        struct Ctx {
                            Walk* w;
                            vector<value>* items;
                            const ValueOps* in;
                            const MapperTable* t;
                            const MapperEntry* e;
                            const ValueOps* ops;
                            const void* p;
                            size_t count;
                            int depth;
                            bool gone;
                        } ctx{&w, &items, in, t, e, ops, p, ops->hashed ? ops->count(p) : 0, depth, false};
                        // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        ops->for_each(p, &ctx, [](void* c, const void* x) {
                            auto* k = static_cast<Ctx*>(c);
                            const uint64_t before = k->w->ran;   // a value's own code (its text form) counted from here
                            const uint64_t m = k->w->below(k->in);
                            // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            k->items->push_back(viewed(*k->w, x, k->in, m, k->t, k->e, k->depth + 1));
                            if (k->w->ran != before && (!k->w->intact() || (k->ops->hashed && k->ops->count(k->p) != k->count))) {
                                k->gone = true;
                                return false;
                            }
                            return true;
                        });
                        if (ctx.gone) {
                            changed();
                        }
                        return list(items);
                    }
                    case ValueKind::tuple: {
                        vector<value> items;
                        for (size_t i = 0; i < ops->fixed_count; ++i) {
                            w.sure(mark);
                            const ValueOps* o = nullptr;
                            const void* x = ops->element_of(p, i, &o);
                            const uint64_t m = w.below(o);
                            // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            items.push_back(viewed(w, x, o, m, nullptr, nullptr, depth + 1));
                        }
                        return list(items);
                    }
                    case ValueKind::map: {
                        // a map of the library's nodes whose keys or values
                        // run the program's code: each entry's node held
                        // (viewed_held_map). Any other: inside the map's own
                        // iteration, left before it steps on when a holder
                        // above moved, or when a hashed map's count changed
                        // (an insert may have rehashed it: its order then
                        // visits entries again or passes them over); a key of
                        // a type of the program's has had its text made before
                        // its entry
                        const bool key_code = key_runs_code(ops->key());
                        // values that are records of plain fields under keys of
                        // the library's run none of the program's code: no check
                        const bool flat = !key_code && ops->inner()->kind == ValueKind::record && w.flat(first_value(p, ops), ops->inner());
                        if (ops->element_hold == ElementHold::node && ops->for_each_held_entry && held_key(ops->key()) && (key_code || !(flat || w.plain(ops->inner())))) {
                            // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            return viewed_held_map(w, p, ops, depth);
                        }
                        object out;
                        struct Ctx {
                            object* out;
                            Walk* w;
                            const ValueOps* in;
                            const ValueOps* ops;
                            const void* p;
                            size_t count;
                            int depth;
                            bool key_code;
                            bool flat;
                            bool gone;
                        } ctx{&out, &w, ops->inner(), ops, p, ops->hashed ? ops->count(p) : 0, depth, key_code, flat, false};
                        // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        ops->for_each_entry(p, &ctx, [](void* c, std::string_view key, const void* x) {   // rules-lint: ok P6: a map whose keys and values run none of the program's code (every map of std among them), or one the walk holds no element of (the program's own, the library's under a key with a JSON form, an immutable one): the open entry of these erased by its own code is core's limit, on the core list (DESIGN 1559); 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            auto* k = static_cast<Ctx*>(c);
                            if (k->key_code) {   // the key's text, made before its entry
                                ++k->w->ran;
                                if (!k->w->intact() || (k->ops->hashed && k->ops->count(k->p) != k->count)) {   // rules-lint: ok P6: the holders on the way checked first, the map's own count read only once they were found where they were
                                    k->gone = true;
                                    return false;
                                }
                            }
                            const uint64_t before = k->w->ran;   // a value's own code (its text form) counted from here
                            const uint64_t m = k->flat ? before : k->w->below(k->in);
                            // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            k->out->set(string(key), viewed(*k->w, x, k->in, m, nullptr, nullptr, k->depth + 1));   // rules-lint: ok P6: the entry core hands over; a key of a JSON form whose text erases it is core's limit, on the core list (DESIGN 1559); 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                            if (k->w->ran != before && (!k->w->intact() || (k->ops->hashed && k->ops->count(k->p) != k->count))) {
                                k->gone = true;
                                return false;
                            }
                            return true;
                        }, false);
                        if (ctx.gone) {
                            changed();
                        }
                        return out;
                    }
                    case ValueKind::record:
                        // 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        return viewed_record(w, p, ops, mark, depth);
                    case ValueKind::variant: {
                        const ValueOps* o = nullptr;
                        const void* x = ops->alternative(p, &o);
                        if (!x) {
                            return value();
                        }
                        Inside in(w, Open{p, ops, x, ops->index(p), Open::Variant});
                        // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                        return viewed(w, x, o, mark, nullptr, nullptr, depth + 1);
                    }
                    default:
                        return value();
                }
            }

            // A map of the library's nodes whose keys or values run the
            // program's code (DESIGN 1511, 1514), in its own order: every
            // entry's node held from core's gathering, which runs none of it;
            // the keys' texts made after it (a string's characters copied, an
            // integer's and a truth's text, a text type's by its
            // to_text, the program's code, each node asked first: an entry an
            // earlier key's text erased is passed over); then each entry, the
            // holders above found where they were and its node asked again:
            // one erased meanwhile is passed over, one added is not written,
            // one whose key is no longer the one gathered (its node taken out,
            // given another key and put back) passed over as erased and added;
            // the entry being read is noted (Open::Node), so that the program's
            // code erasing it ends the walk before it is read again. Its key
            // made a string before its value is walked
            SGCL_NOINLINE value viewed_held_map(Walk& w, const void* p, const ValueOps* ops, int depth) {
                const size_t base = w.held.size();
                const size_t wbase = w.words.size();
                const size_t tbase = w.texts.size();
                const size_t n = ops->count(p);   // the library's: no code of the program; room exact, used again by the maps after
                w.held.reserve(base + n);
                w.words.reserve(wbase + n);
                ops->for_each_held_entry(p, &w, [](void* x, const void* key, const void* v, const tracked_ptr<const void>& owner) -> bool {
                    auto& k = *static_cast<Walk*>(x);
                    k.held.push_back(Walk::HeldEntry{key, v, 0, 0, uint32_t(k.words.size())});
                    k.words.push_back(owner);
                    return true;
                });
                const ValueOps* ko = ops->key();
                const size_t end = w.held.size();
                uint64_t mark = w.ran;
                for (size_t i = base; i < end; ++i) {
                    Walk::HeldEntry& h = w.held[i];
                    switch (ko->kind) {
                        case ValueKind::string: {
                            const size_t n = ko->count(h.key);
                            h.at = w.texts.size();
                            h.size = n;
                            w.texts.append(reinterpret_cast<const char*>(ko->byte_data(h.key)), n);   // rules-lint: ok P6: a key of the library's string kind: byte_data and count run no code of the program; its node held by the walk's word
                            break;
                        }
                        case ValueKind::signed_integer:
                        case ValueKind::unsigned_integer: {
                            char buf[24];
                            const size_t n = ko->number_text(h.key, buf);
                            h.at = w.texts.size();
                            h.size = n;
                            w.texts.append(buf, n);
                            break;
                        }
                        case ValueKind::boolean: {
                            const std::string_view t = ko->get_bool(h.key) ? "true" : "false";   // as core's key text writes one
                            h.at = w.texts.size();
                            h.size = t.size();
                            w.texts.append(t);
                            break;
                        }
                        default: {
                            w.sure(mark);
                            if (!ops->held_in(p, w.words[h.hold].get())) {
                                h.value = nullptr;
                                break;
                            }
                            ++w.ran;   // the key's to_text
                            const string t = ko->get_text(h.key);
                            h.at = w.texts.size();
                            h.size = t.size();
                            w.texts.append(t.as_string_view());
                            break;
                        }
                    }
                }
                object out;
                const ValueOps* in = ops->inner();
                for (size_t i = base; i < end; ++i) {
                    w.sure(mark);
                    const Walk::HeldEntry h = w.held[i];   // a copy: the maps below append to held
                    if (!h.value || !ops->held_in(p, w.words[h.hold].get())) {
                        continue;   // erased by the program's code meanwhile
                    }
                    if (!w.key_as_gathered(ko, h)) {
                        continue;   // given another key meanwhile: erased and added again
                    }
                    const string key(w.text_of(h));
                    Inside inside(w, Open{p, ops, w.words[h.hold].get(), 0, Open::Node});
                    const uint64_t m = w.below(in);
                    // rules-lint: ok 65 levels: depth compared at viewed's entry, a value deeper than 64 levels cut there (the page says so)
                    out.set(key, viewed(w, h.value, in, m, nullptr, nullptr, depth + 1));
                }
                w.held.resize(base);
                w.words.resize(wbase);
                w.texts.resize(tbase);
                return out;
            }
        }

        value viewed_value(const void* p, const sgcl::detail::ValueOps* ops, sgcl::detail::CallView call) {
            sgcl::detail::ViewSet views;
            sgcl::detail::FieldFrames frames;
            views.use(call);
            Walk w{views, frames};
            return viewed(w, p, ops, 0, nullptr, nullptr, 0);
        }
    }
}
