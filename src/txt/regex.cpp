//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/regex.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/empty.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>
#include <sgcl/txt/detail/regex_vm.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/regex.h>
#include <src/txt/regex_state.h>
#include <sgcl/core/make_tracked.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    auto regex::group_index(string_view name) const -> optional<size_t> {
        detail::held(_state, "txt::regex");
        for (const auto& g : _state->prog.names) {
            if (_state->pattern.as_string_view().substr(g.at, g.size) == name) {
                return size_t(g.group);
            }
        }
        return nullopt;
    }

    auto regex::_built(const string& pattern) noexcept -> tracked_ptr<const detail::RegexState> {
        auto state = make_tracked<detail::RegexState>();
        state->pattern = pattern;
        detail::RegexTree tree;
        if (detail::RegexParser(state->pattern.as_string_view()).parse(tree)) {
            detail::regex_literal_past_stack();   // read where it was compiled: the stack's net is the one refusal left
        }
        detail::Program prog;
        detail::RegexCompiler(tree, prog).compile();
        state->prog.assign(prog);
        return tracked_ptr<const detail::RegexState>(std::move(state));
    }
}

namespace sgcl::inline v1::txt {
    auto match::_index_of(std::string_view name) const noexcept -> optional<size_t> {
        if (!_state) {
            return nullopt;
        }
        for (const auto& g : _state->prog.names) {
            if (_state->pattern.as_string_view().substr(g.at, g.size) == name) {
                return size_t(g.group);
            }
        }
        return nullopt;
    }

    match match::_made(const tracked_ptr<const detail::RegexState>& state,
                       const string_slice& subject, const size_t* caps) noexcept {
        match m;
        m._subject = subject;
        m._begin = caps[0];
        m._end = caps[1];
        size_t groups = state->prog.groups;
        if (groups) {
            m._slots.assign(caps + 2, 2 * groups);
        }
        if (groups || !state->prog.names.empty()) {
            m._state = state;
        }
        return m;
    }

    regex_matches::iterator::iterator(tracked_ptr<const detail::RegexState> state, const string_slice& text) noexcept
    : _state(std::move(state))
    , _text(text) {
        _step(0);
    }

    void regex_matches::iterator::_step(size_t from) noexcept {
        if (!_state || from > _text.size()) {
            _done = true;
            return;
        }
        if (!_machine) {
            // One machine for the iterator's whole walk rather than one
            // a match: its scratch is sized from the program and does
            // not change, and building it was 40 ns of the 151 a match
            // cost. The iterator's own, made at its first step: a copy
            // of an iterator starts without one and makes its own when
            // it is stepped (DESIGN 666), so copies walk on their own.
            //
            // Plain memory of one owner rather than managed. The machine
            // is a plain engine that holds a reference to the program
            // and a string_view over the characters, which are two raw
            // pointers into managed memory, and a managed object is the
            // one place such a pointer may not live: the collector
            // classified the words as data and then found addresses of
            // live objects in them, and said so on stderr in every build
            // with assertions on. It never had to be managed to be safe
            // — what keeps the program and the characters alive is
            // _state and _text, which sit beside it in the iterator, so
            // the machine cannot outlive what it points into however the
            // iterator is passed about.
            _machine = std::make_unique<detail::Matcher>(_state->prog, std::string_view(_text.data(), _text.size()),
                                                         2 * (size_t(_state->prog.groups) + 1));
        }
        size_t ncap = 2 * (size_t(_state->prog.groups) + 1);
        size_t room[detail::InlineCaps];
        std::vector<size_t> wider;
        size_t* caps = room;
        if (ncap > detail::InlineCaps) {
            wider.resize(ncap);
            caps = wider.data();
        }
        if (!_machine->run(from, caps)) {
            _done = true;
            return;
        }
        _match = match::_made(_state, _text, caps);
        _next = caps[1];
        if (caps[0] == caps[1]) {
            // no width: the next search starts a whole code point
            // on, or this match would be found again forever
            _next += _next < _text.size()
                ? utf8::decode(std::string_view(_text.data(), _text.size()), _next).second
                : 1;
        }
        _done = false;
    }

    auto regex::pattern() const -> const string& {
        detail::held(_state, "txt::regex");
        return _state->pattern;
    }

    size_t regex::group_count() const {
        detail::held(_state, "txt::regex");
        return _state->prog.groups;
    }

    bool regex::full_match(string_view text) const {
        detail::held(_state, "txt::regex");
        size_t caps[2];
        detail::Matcher machine(detail::LentBlock{}, _state->prog, text, 2);
        return machine.run(0, caps, true);
    }

    bool regex::contains(string_view text) const {
        detail::held(_state, "txt::regex");
        size_t caps[2];
        detail::Matcher machine(detail::LentBlock{}, _state->prog, text, 2);
        return machine.run(0, caps);
    }

    auto regex::split(const string& text, size_t limit) const -> vector<string_slice> {
        detail::held(_state, "txt::regex");
        return split(text.as_slice(), limit);
    }

    auto regex::find(const string_slice& text, size_t from) const -> optional<match> {
        detail::held(_state, "txt::regex");
        if (from > text.size()) {
            return nullopt;
        }
        if (from && from < text.size()) {
            from = _point_start(text, from);
        }
        size_t ncap = _ncap();
        detail::Matcher machine(detail::LentBlock{}, _state->prog, _view(text), ncap);
        size_t room[detail::InlineCaps];
        std::vector<size_t> wider;
        size_t* caps = room;
        if (ncap > detail::InlineCaps) {
            wider.resize(ncap);
            caps = wider.data();
        }
        if (!machine.run(from, caps)) {
            return nullopt;
        }
        // the match holds its text, the slice given and its owner
        return match::_made(_state, text, caps);
    }

    auto regex::split(const string_slice& text, size_t limit) const -> vector<string_slice> {
        detail::held(_state, "txt::regex");
        vector<string_slice> out;
        // where the next piece begins, and where the next search
        // does: a match of no width moves the second on by a whole
        // code point and leaves the first where the match was, or
        // the code point between two such matches would be lost
        size_t piece = 0;
        size_t search = 0;
        size_t caps[2];
        detail::Matcher machine(detail::LentBlock{}, _state->prog, _view(text), 2);
        while (!limit || out.size() + 1 < limit) {
            if (search > text.size() || !machine.run(search, caps)) {
                break;
            }
            bool nothing = caps[0] == caps[1];
            out.push_back(text.subslice(piece, caps[0] - piece));
            piece = caps[1];
            search = caps[1] + (nothing ? _one_point(text, caps[1]) : 0);
            if (nothing && caps[1] >= text.size()) {
                break;
            }
        }
        out.push_back(text.subslice(piece, text.size() - piece));
        return out;
    }

    size_t regex::program_size() const {
        detail::held(_state, "txt::regex");
        return _state->prog.insts.size();
    }

    size_t regex::_ncap() const noexcept {
        return 2 * (size_t(_state->prog.groups) + 1);
    }

    expected<regex, detail::RegexFaultAt> detail::RegexAccess::compile(const string& pattern, size_t max_units, size_t max_steps,
                                                                          RegexCost& cost) noexcept {
        cost = RegexCost{};
        detail::RegexTree tree;
        detail::Program prog;
        RegexFaultAt fault;
        {
            detail::RegexParser parser(pattern.as_string_view());
            fault = parser.parse(tree);
            cost.steps = parser.steps();   // the classes sealed, each once
        }
        if (fault) {
            return unexpected(fault);
        }
        // the program's memory before any of it is written: its length off
        // the tree and its classes' bytes (Program::units)
        const size_t length = detail::program_length(tree);
        size_t class_bytes = 0;
        for (const CharClass& c : tree.classes) {
            class_bytes += c.bytes();
        }
        cost.units = length + (class_bytes + sizeof(Inst) - 1) / sizeof(Inst);
        if (cost.steps > max_steps) {
            cost.over = true;
            return unexpected(RegexFaultAt{RegexFault::too_large, 0});
        }
        if (length > MaxRegexInsts) {
            return unexpected(RegexFaultAt{RegexFault::too_large, 0});   // the engine's own: past it wherever it is
        }
        if (cost.units > max_units) {
            cost.over = true;
            return unexpected(RegexFaultAt{RegexFault::too_large, 0});
        }
        detail::RegexCompiler compiler(tree, prog, length, max_steps - cost.steps);
        fault = compiler.compile();
        cost.steps += compiler.steps();
        if (fault) {
            cost.over = !compiler.past_own_steps();   // within the length, so by the steps
            return unexpected(fault);
        }
        auto state = make_tracked<detail::RegexState>();
        state->pattern = pattern;
        state->prog.assign(prog);
        return regex(tracked_ptr<const detail::RegexState>(std::move(state)));
    }

    size_t detail::RegexAccess::units(const regex& re) noexcept {
        return re._state->prog.units();
    }

    size_t detail::RegexAccess::work(const regex& re) noexcept {
        return re._state->prog.work;
    }

    size_t detail::RegexAccess::required_size(const regex& re) noexcept {
        return re._state->prog.required.size();
    }

    detail::RegexRun detail::RegexAccess::contains(const regex& re, string_view text, uint64_t max_steps) noexcept {
        size_t caps[2];
        detail::Matcher machine(detail::LentBlock{}, re._state->prog, text, 2);
        machine.count_steps(max_steps);
        RegexRun out;
        out.matched = machine.run(0, caps);
        out.steps = machine.steps();
        out.cut = machine.cut();
        return out;
    }

    expected<regex, regex_error> regex::_compile(const string& pattern) noexcept {
        detail::RegexTree tree;
        auto fault = detail::RegexParser(pattern.as_string_view()).parse(tree);
        detail::Program prog;
        if (!fault) {
            fault = detail::RegexCompiler(tree, prog).compile();
        }
        if (fault) {
            return unexpected(regex_error(
                format("sgcl::txt::regex: {} (at byte {} of the pattern)",
                       detail::text_of(fault.fault), fault.at),
                fault.at));
        }
        auto state = make_tracked<detail::RegexState>();
        // the group names are where they stand in the pattern, so the
        // state has to hold the very text the tree was read from
        state->pattern = pattern;
        state->prog.assign(prog);
        return regex(tracked_ptr<const detail::RegexState>(std::move(state)));
    }

    size_t regex::_point_start(const string_slice& text, size_t at) noexcept {
        if ((uint8_t(text[at]) & 0xC0) != 0x80) {
            return at;
        }
        std::string_view view(text.data(), text.size());
        for (size_t back = 1; back <= 3 && back <= at; ++back) {
            if ((uint8_t(view[at - back]) & 0xC0) != 0x80) {
                size_t n = utf8::decode(view, at - back).second;
                return n > back ? at - back + n : at;
            }
        }
        return at;
    }

    void regex::_expand(std::string& out, std::string_view with, std::string_view text,
                 const size_t* caps, size_t ncap) const noexcept {
        for (size_t i = 0; i < with.size();) {
            if (with[i] != '$') {
                size_t next = with.find('$', i);
                out.append(with.substr(i, next - i));
                i = next == std::string_view::npos ? with.size() : next;
                continue;
            }
            if (i + 1 >= with.size()) {
                out.push_back('$');
                break;
            }
            char c = with[i + 1];
            if (c == '$') {
                out.push_back('$');
                i += 2;
                continue;
            }
            size_t group = npos;
            size_t after = i;
            if (c == '{') {
                size_t close = with.find('}', i + 2);
                if (close == std::string_view::npos) {
                    out.push_back('$');
                    ++i;
                    continue;
                }
                std::string_view name = with.substr(i + 2, close - i - 2);
                group = _group_of(name);
                after = close + 1;
            } else if (c >= '0' && c <= '9') {
                size_t k = i + 1;
                size_t value = 0;
                while (k < with.size() && with[k] >= '0' && with[k] <= '9') {
                    value = _digit(value, with[k]);
                    ++k;
                }
                group = value;
                after = k;
            } else {
                out.push_back('$');
                ++i;
                continue;
            }
            if (group != npos && 2 * group + 1 < ncap) {
                size_t from = caps[2 * group];
                size_t to = caps[2 * group + 1];
                if (from != detail::NoPos && to != detail::NoPos) {
                    out.append(text.substr(from, to - from));
                }
            }
            i = after;
        }
    }

    size_t regex::_group_of(std::string_view name) const noexcept {
        if (!name.empty() && name[0] >= '0' && name[0] <= '9') {
            size_t value = 0;
            for (char c : name) {
                if (c < '0' || c > '9') {
                    return npos;
                }
                value = _digit(value, c);
            }
            return value;
        }
        for (const auto& g : _state->prog.names) {
            if (_state->pattern.as_string_view().substr(g.at, g.size) == name) {
                return size_t(g.group);
            }
        }
        return npos;
    }

    auto regex::_replace(string_view text, string_view with, size_t limit) const -> string {
        detail::held(_state, "txt::regex");
        std::string out;
        out.reserve(text.size());
        std::string_view view = text;
        size_t ncap = _ncap();
        detail::Matcher machine(detail::LentBlock{}, _state->prog, view, ncap);
        size_t room[detail::InlineCaps];
        std::vector<size_t> wider;
        size_t* caps = room;
        if (ncap > detail::InlineCaps) {
            wider.resize(ncap);
            caps = wider.data();
        }
        size_t at = 0;
        size_t done = 0;
        while (done < limit && at <= view.size() && machine.run(at, caps)) {
            out.append(view.substr(at, caps[0] - at));
            _expand(out, with, view, caps, ncap);
            ++done;
            at = caps[1];
            if (caps[0] == caps[1]) {
                if (caps[1] >= view.size()) {
                    break;
                }
                size_t width = utf8::decode(view, caps[1]).second;
                out.append(view.substr(caps[1], width));
                at = caps[1] + width;
            }
        }
        out.append(view.substr(std::min(at, view.size())));
        return string(out.data(), out.size());
    }
}

namespace sgcl::inline v1::txt {
    string regex::_replace_erased(const string_slice& text, void* f, void (*piece)(void*, const match&, std::string&),
                                  size_t limit) const {
        detail::held(_state, "txt::regex");
        std::string out;
        out.reserve(text.size());
        std::string_view view = _view(text);
        size_t ncap = _ncap();
        detail::Matcher machine(detail::LentBlock{}, _state->prog, view, ncap);
        size_t room[detail::InlineCaps];
        std::vector<size_t> wider;
        size_t* caps = room;
        if (ncap > detail::InlineCaps) {
            wider.resize(ncap);
            caps = wider.data();
        }
        size_t at = 0;
        size_t done = 0;
        while (done < limit && at <= view.size() && machine.run(at, caps)) {
            out.append(view.substr(at, caps[0] - at));
            match m = match::_made(_state, text, caps);
            piece(f, m, out);
            ++done;
            at = caps[1];
            if (caps[0] == caps[1]) {
                if (caps[1] >= view.size()) {
                    break;
                }
                size_t width = utf8::decode(view, caps[1]).second;
                out.append(view.substr(caps[1], width));
                at = caps[1] + width;
            }
        }
        out.append(view.substr(std::min(at, view.size())));
        return string(out.data(), out.size());
    }
}

namespace sgcl::inline v1::txt {
    auto match::group(size_t n) const noexcept -> optional<string_slice> {
        if (!n) {
            return text();
        }
        if (n > group_count()) {
            return nullopt;
        }
        size_t from = _slots[2 * (n - 1)];
        size_t to = _slots[2 * (n - 1) + 1];
        if (from == detail::NoPos || to == detail::NoPos) {
            return nullopt;
        }
        return _piece(from, to);
    }

    auto regex_matches::count() const noexcept -> size_type {
        size_t n = 0;
        for (auto it = begin(); it != end(); ++it) {
            ++n;
        }
        return n;
    }
}

namespace sgcl::inline v1::txt {
    expected<regex, regex_error> regex::compile(const string& pattern) noexcept {
        return _compile(pattern);
    }
}

namespace sgcl::inline v1::txt {
    size_t regex::count(string_view text) const {
        detail::held(_state, "txt::regex");
        // the steps of regex_matches::iterator over the view: each search
        // from the end of the last match, a match of no width moved on by a
        // whole code point
        const std::string_view view = text;
        size_t ncap = _ncap();
        detail::Matcher machine(detail::LentBlock{}, _state->prog, view, ncap);
        size_t room[detail::InlineCaps];
        std::vector<size_t> wider;
        size_t* caps = room;
        if (ncap > detail::InlineCaps) {
            wider.resize(ncap);
            caps = wider.data();
        }
        size_t n = 0;
        for (size_t from = 0; from <= view.size() && machine.run(from, caps); ++n) {
            from = caps[1];
            if (caps[0] == caps[1]) {
                from += from < view.size() ? utf8::decode(view, from).second : 1;
            }
        }
        return n;
    }
}
