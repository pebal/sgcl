//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/regex_set.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>
#include <src/txt/regex_set_state.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        SetMatcher::SetMatcher(const RegexSetState& s, std::string_view text) noexcept
        : _s(s)
        , _code(s.prog.insts.data())
        , _classes(s.prog.classes.data())
        , _items(s.prog.items.data())
        , _text(text)
        , _n(s.prog.insts.size())
        , _block(std::make_unique_for_overwrite<uint32_t[]>(5 * _n + 2)) {   // a split pushes two: the stack 2n + 2
            _gen = _block.get();
            _clist = _gen + _n;
            _nlist = _clist + _n;
            _stack = _nlist + _n;
            for (size_t i = 0; i < _n; ++i) {
                _gen[i] = 0;
            }
        }
    }

    auto regex_set::_built(std::initializer_list<detail::RegexPattern> patterns) noexcept -> tracked_ptr<const detail::RegexSetState> {
        auto state = make_tracked<detail::RegexSetState>();
        std::vector<detail::Program> parts;
        parts.reserve(patterns.size());
        for (const auto& p : patterns) {
            state->patterns.push_back(string(p.view().data(), p.view().size()));
            detail::RegexTree tree;
            if (detail::RegexParser(p.view()).parse(tree)) {
                detail::regex_literal_past_stack();   // read where it was compiled: the stack's net is the one refusal left
            }
            parts.emplace_back();
            detail::RegexCompiler(tree, parts.back()).compile();
        }
        detail::join_programs(*state, parts);
        return tracked_ptr<const detail::RegexSetState>(std::move(state));
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        void join_programs(RegexSetState& s, std::vector<Program>& parts) noexcept {
            // the joined program's exact room at once (fix-jsonpath-reserve:
            // grown by doubling beside the parts, the instructions and
            // their owners held up to 3.7 times the parts at the last
            // doubling's copy, and allocated 5.2 times; now the parts, the
            // joined program and its owners, 2.25 times), written straight
            // into managed memory (KeptProgram; DESIGN 1378): the parts are
            // the compile's own, plain, and freed by it
            KeptProgram& out = s.prog;
            size_t all_insts = 0, all_classes = 0, all_items = 0;
            for (const Program& p : parts) {
                all_insts += p.insts.size();
                all_classes += p.classes.size();
                for (const CharClass& c : p.classes) {
                    all_items += c.items.size();
                }
            }
            out.insts.reserve(out.insts.size() + all_insts);
            s.owner.reserve(s.owner.size() + all_insts);
            if (all_classes) {
                out.classes.reserve(out.classes.size() + all_classes);
            }
            if (all_items) {
                out.items.reserve(out.items.size() + all_items);
            }
            s.parts.reserve(s.parts.size() + parts.size());
            for (uint32_t k = 0; k < parts.size(); ++k) {
                Program& p = parts[k];
                uint32_t base = uint32_t(out.insts.size());
                uint32_t classes = uint32_t(out.classes.size());
                for (Inst i : p.insts) {
                    switch (i.op) {
                    case Opcode::split:
                        i.x += base;
                        i.y += base;
                        break;
                    case Opcode::jump:
                        i.x += base;
                        break;
                    case Opcode::klass:
                        i.x += classes;
                        break;
                    case Opcode::match:
                        i.x = k;
                        break;
                    default:
                        break;
                    }
                    out.insts.push_back(i);
                    s.owner.push_back(k);
                }
                for (const CharClass& c : p.classes) {
                    out.add_class(c);
                }
                out.class_bytes += p.class_bytes;
                out.work += p.work;
                SetPattern info;
                info.start = base + p.start;
                info.anchored = p.anchored;
                info.required = p.required.empty() ? string() : string(p.required);
                info.required_skip = p.required_skip;
                info.first_known = p.first_known;
                for (int w = 0; w < 4; ++w) {
                    info.first[w] = p.first[w];
                }
                s.parts.push_back(std::move(info));
            }
        }
    }

    size_t regex_set::size() const noexcept {
        return _state->patterns.size();
    }

    auto regex_set::pattern(size_t i) const noexcept -> const string& {
        return _state->patterns[i];
    }

    void regex_set::_run(string_view text, std::vector<uint64_t>& found, bool one) const noexcept {
        if (_state->patterns.empty()) {
            return;
        }
        detail::SetMatcher machine(*_state, text);
        machine.run(found, _state->patterns.size(), one);
    }

    expected<regex_set, regex_error> regex_set::_compile(span<const string> patterns) noexcept {
        auto state = make_tracked<detail::RegexSetState>();
        std::vector<detail::Program> parts;
        parts.reserve(patterns.size());
        // the programs' memory in all, in instructions' worth: each one's
        // instructions and its classes' bytes (Program::units), sixteen
        // times a regex's ceiling; a pattern compiled under what is left
        // of it, so one past it is refused before any of its program is
        // written (its length counted off its tree, program_length)
        constexpr size_t Budget = size_t(detail::MaxRegexInsts) * 16;
        size_t total = 0;
        for (size_t k = 0; k < patterns.size(); ++k) {
            const string& pattern = patterns[k];
            detail::RegexTree tree;
            auto fault = detail::RegexParser(pattern.as_string_view()).parse(tree);
            parts.emplace_back();
            if (!fault) {
                fault = detail::RegexCompiler(tree, parts.back(), Budget - total).compile();
            }
            total += parts.back().units();
            if (!fault && total > Budget) {
                fault = detail::RegexFaultAt{detail::RegexFault::too_large, 0};
            }
            if (fault) {
                return unexpected(regex_error(
                    format("sgcl::txt::regex_set: pattern {}: {} (at byte {} of the pattern)", k,
                           detail::text_of(fault.fault), fault.at),
                    fault.at));
            }
            state->patterns.push_back(pattern);
        }
        detail::join_programs(*state, parts);
        return regex_set(tracked_ptr<const detail::RegexSetState>(std::move(state)));
    }
}

namespace sgcl::inline v1::txt {
    auto regex_set::matches(string_view text) const noexcept -> vector<size_t> {
        std::vector<uint64_t> found;
        _run(text, found, false);
        vector<size_t> out;
        for (size_t w = 0; w < found.size(); ++w) {
            for (uint64_t bits = found[w]; bits; bits &= bits - 1) {
                out.push_back(w * 64 + size_t(__builtin_ctzll(bits)));
            }
        }
        return out;
    }

    bool regex_set::contains(string_view text) const noexcept {
        std::vector<uint64_t> found;
        _run(text, found, true);
        for (uint64_t w : found) {
            if (w) {
                return true;
            }
        }
        return false;
    }
}
