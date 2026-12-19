//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/detail/levels.h>
#include <sgcl/io/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <dirent.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io {
    // Glob patterns as the shell and Python's glob have them, beyond Go's
    // (io::path::match and io::path::glob stay Go's filepath.Match and
    // Glob): `**` as a whole component, zero or more directories; `{a,b}`
    // braces, nested, expanded when the pattern is compiled; `*`, `?`,
    // `[...]` (`!` or `^` negating, ranges of code points) and `\`
    // escaping, per component as path::match has them; a trailing `/` for
    // directories only. A compiled pattern (glob_pattern) matches a path
    // by itself, apart from any walk; io::glob walks the file system with
    // it. What a walk yields is Python's glob(recursive=True), its oracle:
    // `a/**` yields `a/` and everything under it, a pattern ending in `/`
    // the directories with their slash; wildcards pass over names that
    // begin with "." unless the pattern's component begins with one
    // (Python's hidden files; glob_options::hidden takes them in); `**`
    // enters no link to a directory (no loops; Python follows them); the
    // result is sorted by its bytes, each path once.

    // How a pattern matches beyond its text
    struct glob_options {
        bool hidden = false;   // wildcards match names beginning with "." too (Python's include_hidden)
    };

    class glob_pattern;

    namespace detail {
        struct GlobForms;   // src/io/element_match.h (the library's alone)

        // One alternative of a pattern, its braces expanded: the components
        // between the separators ("**" as it is), rooted at "/" or not,
        // for directories only (a trailing "/") or not
        struct GlobAlternative {
            vector<string> parts;
            bool rooted = false;
            bool dir_only = false;
            bool star = false;   // a `**` among the parts
            // bit i: parts[i] holds *, ?, [ or a backslash, found once when
            // the pattern is compiled, not at each component a match
            // compares (a part past the 32nd is looked at when matched); in
            // the padding after the flags
            uint32_t meta = 0;
            // the parts with a wildcard compiled once (glob_compile): for
            // each part its form in `forms`, or UINT32_MAX for a literal
            // one; both empty for an alternative without wildcards
            vector<uint32_t> form_of;
            tracked_ptr<GlobForms> forms;
        };

        class GlobState final {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(GlobState) == 40);
                static_assert(alignof(GlobState) == 8);
                static_assert(offsetof(GlobState, text) == 0);
                static_assert(offsetof(GlobState, hidden) == 8);
                static_assert(offsetof(GlobState, literal) == 9);
                static_assert(offsetof(GlobState, alternatives) == 16);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
        public:
            string text;
            bool hidden = false;
            bool literal = true;
            vector<GlobAlternative> alternatives;
        };

        inline constexpr size_t GlobMaxAlternatives = 1024;

        // The parts a run between two `**` may compare a place it is tried
        // at, on average, before it is searched by its blocks of literal
        // parts instead (glob_match_stars)
        inline constexpr size_t GlobRunTestsAPlace = 4;

        // The parts with a wildcard of a run between two `**` at most: the
        // search of such a run tests each of them at a place where its
        // literal parts agree, at most this many tests a component of the
        // path; the compile refuses a pattern with more
        inline constexpr size_t GlobMaxRunWildcards = 64;

        // The same parts counted in all the alternatives at most: each
        // alternative searches its runs on its own, so these bound the tests
        // of a match together (4096 a component of the path; with a path of
        // 64 KiB, path::detail::MaxMatchSubject, the worst pattern takes
        // DESIGN 603's time). The fuzz seed nested-braces-long-components,
        // 612 alternatives, holds 2448
        inline constexpr size_t GlobMaxRunWildcardsTotal = 4096;

        // Where a class that begins at p (a '[') ends: the index of its ']',
        // npos when it does not close (path::detail::valid_pattern's rules)
        SGCL_API size_t glob_class_end(std::string_view s, size_t p) noexcept;

        // The bytes of all the alternatives together: a pattern of 1 MB
        // with ten pairs of braces would be 1024 copies of itself
        inline constexpr size_t GlobMaxExpandedBytes = size_t(16) << 20;

        // The components of all the alternatives together, counted before
        // anything is expanded as their separators and one more for each
        // alternative (at least as many as there are: "a//b" counts 3):
        // each is a word of the compiled pattern that the collector reads
        // at every cycle and a match may test (188 alternatives of 37 000
        // components each, 7 million, took 6 s a compile in the fuzzing's
        // build; DESIGN 603)
        inline constexpr size_t GlobMaxComponents = size_t(64) << 10;

        // How many alternatives a part of a pattern stands for and their
        // bytes together, saturated far above the limits (a value past a
        // limit is all that is asked of it). A part's figures never exceed
        // those of the whole pattern (a product of factors of at least
        // one, a sum), so a part past a limit refuses the pattern at once
        struct GlobCount {
            uint64_t count = 1;
            uint64_t bytes = 0;
            uint64_t slashes = 0;   // the separators of all the alternatives
        };

        inline constexpr uint64_t GlobSaturated = uint64_t(1) << 50;

        SGCL_API uint64_t glob_add(uint64_t a, uint64_t b) noexcept;

        SGCL_API uint64_t glob_mul(uint64_t a, uint64_t b) noexcept;

        // a then b: every pair of their alternatives
        SGCL_INLINE_HOT GlobCount glob_then(GlobCount a, GlobCount b) noexcept {
            return {glob_mul(a.count, b.count), glob_add(glob_mul(a.bytes, b.count), glob_mul(b.bytes, a.count)),
                    glob_add(glob_mul(a.slashes, b.count), glob_mul(b.slashes, a.count))};
        }

        // a or b: the alternatives of both
        SGCL_INLINE_HOT GlobCount glob_or(GlobCount a, GlobCount b) noexcept {
            return {glob_add(a.count, b.count), glob_add(a.bytes, b.bytes), glob_add(a.slashes, b.slashes)};
        }

        SGCL_INLINE_HOT bool glob_too_many(GlobCount c) noexcept {
            return c.count > GlobMaxAlternatives || c.bytes > GlobMaxExpandedBytes || glob_add(c.count, c.slashes) > GlobMaxComponents;
        }

        // A pattern's braces as a tree over the pattern's bytes: a sequence
        // of spans written as they are and of braces, a brace a list of
        // sequences, its alternatives
        struct GlobItem {
            uint32_t from = 0;
            uint32_t to = 0;
            uint32_t brace = UINT32_MAX;   // a brace's index, or UINT32_MAX for the span [from, to)
        };

        struct GlobBraces {
            std::vector<std::vector<GlobItem>> sequences;   // 0: the whole pattern
            std::vector<std::vector<uint32_t>> braces;      // a brace's alternatives, sequences
        };

        // The alternatives of the tree written into `out` in turn, by a
        // walk with stacks of its own (no recursion: 1023 braces nested are
        // 1023 levels, which a frame each would take from a stack of 512 KB
        // in a sanitizer's build). A node is a step still to come, the
        // item `at` of a sequence and the node after the sequence; a frame
        // a brace being expanded, the alternative it takes next and what the
        // text and the nodes were when it was reached
        SGCL_API void glob_generate(const GlobBraces& t, std::string_view s, std::vector<std::string>& out);

        // The pattern's braces expanded into `out`, in the order of the
        // shell's expansion (the leftmost outermost brace first, its
        // alternatives in turn): a '{' that closes and holds a comma at its
        // level is a brace, any other '{' a character, as in the shell;
        // false past GlobMaxAlternatives or GlobMaxExpandedBytes.
        //
        // Linear in the pattern and in what it expands to: one pass pairs
        // every '{' with the '}' that closes it (a stack of the open ones)
        // and finds the commas at each one's level, the escapes and the
        // classes stepped over (a class that does not close means that none
        // after it does, so it is looked for once); a second pass builds
        // the tree of the braces and counts their alternatives and bytes,
        // refusing the pattern as soon as a part passes a limit, before
        // anything is expanded; the alternatives are then written from the
        // tree, never parsed again. "{"×100000 took 5·10^9 steps (audit
        // io-slog 17), and "{a,b}"×20000 paired the pattern again at every
        // level of the expansion before a limit was looked at: billions of
        // steps, gigabytes, a stack overflow (final review of P27)
        SGCL_API bool glob_expand(std::string_view s, std::vector<std::string>& out);

        // A name the component may stand for, by the hidden rule: a name
        // beginning with "." only when the component begins with one too
        // (or hidden is set), "." and ".." never by a wildcard
        SGCL_API bool glob_visible(std::string_view part, std::string_view name, bool hidden) noexcept;

        // One component of the pattern against one of a name
        SGCL_API bool glob_component(std::string_view part, std::string_view name, bool hidden) noexcept;

        // A component of the path matched: its place in the path (8 bytes,
        // not a view's 16)
        struct GlobName {
            uint32_t at;
            uint32_t size;
        };

        // The components of a path against an alternative's with `**`, which
        // stands for any number of them (none hidden, unless hidden is set;
        // "." and ".." never). The parts before the first `**` match the
        // path's first components, the parts after the last one its last;
        // each run of parts between two `**` is matched where it first can
        // begin after the run before it, the `**` before it passing over
        // visible components only: a part that matches a hidden name
        // matches no visible one (glob_visible), so an earlier place never
        // takes a match away from what follows. No recursion (fuzz-caps: a
        // bit for each pair of a `**` and a component before, 252 MB for a
        // pattern of 300 KB). A run is tried at each component in turn,
        // nothing allocated; a run whose tries compare more than
        // GlobRunTestsAPlace parts a place is searched from there on by its
        // blocks of literal parts in the path's bytes, its wildcard parts
        // tested where those agree: linear in the path's bytes and the
        // run's times its wildcard parts (GlobMaxRunWildcards), its bytes
        // and a table of 4 bytes a byte allocated (fix-glob-dos: a literal
        // run of 38 119 parts tried at each of 100 000 components took
        // minutes).
        // A `**` that ends the pattern and stands for no component matches
        // the directory itself, which the walk writes with its slash ("a/"
        // for "a/**", as Python's glob and its translate have it): the
        // path's trailing "/" is asked for then. `tries`, when given, counts
        // the places a run between two `**` was tried at, a component a
        // search in the bytes read (a test's measure of the work).
        // `hidden_names`, when given, the places of the components a `**`
        // may not pass over, in order, found once for all the alternatives
        // (glob_match): the components after the last run are then not read
        // again for each one (fix-glob-dos (b): 1024 alternatives "a^k*/**"
        // each read all 500 000 components of a path ending in ".h")
        SGCL_API bool glob_match_stars(const GlobAlternative& a, std::string_view path, const std::vector<GlobName>& names, bool hidden, bool trailing,
                                       size_t* tries = nullptr, const std::vector<uint32_t>* hidden_names = nullptr) noexcept;

        // Without `**`: the components one by one against the path's, as they
        // come, nothing allocated
        SGCL_API bool glob_match_plain(const GlobAlternative& a, std::string_view path, size_t at, bool hidden) noexcept;

        SGCL_API bool glob_match(const GlobState& s, std::string_view path) noexcept;

        // The pattern compiled: braces expanded, each alternative split at
        // its separators and every component checked; the error's reason
        // for a malformed one
        SGCL_API expected<tracked_ptr<GlobState>, error> glob_compile(const string& text, const glob_options& options);

        struct GlobAccess;
    }

    // A glob pattern, compiled: its braces expanded, its components
    // checked, matched against a path by itself (match) or walked over the
    // file system (io::glob). A handle of one word, immutable, its copies
    // the same pattern.
    class glob_pattern final {
    public:
        // The pattern a literal in the program spells, compiled: what parse
        // gives, or bad_expected_access<io::error> with parse's error for a
        // malformed one (DESIGN 234: a pattern from outside is parsed, one
        // the program wrote is constructed)
        explicit glob_pattern(const string& pattern, const glob_options& options = {})
        : glob_pattern(parse(pattern, options).value()) {
        }

        // The pattern compiled: its braces expanded, its components checked;
        // errc::invalid_pattern for a malformed one (a class that does not
        // close or holds a range backwards, a '\' at the end, more than 64
        // '?' and classes in a part of a component between two '*', more
        // than 64 components with a wildcard in a run between two `**` or
        // 4096 in all the alternatives, more than 1024 alternatives of its
        // braces, more than 64 Ki components in all of them)
        SGCL_API static expected<glob_pattern, error> parse(const string& pattern, const glob_options& options = {}) noexcept;

        // Whether the path matches: its components, separated by "/", against
        // the pattern's, `**` over any number of them, a wildcard over no
        // hidden name (unless options.hidden); a path ending in "/" is a
        // directory, matched only by a pattern ending in "/" (which asks for
        // one) or in `**` ("a/" by "a/**", the directory itself, as the walk
        // writes it); the path as it is written, not cleaned; a path longer
        // than 64 KiB (path::detail::MaxMatchSubject) matches nothing.
        // Python's glob.translate is its oracle. What io::glob tests each
        // path with
        SGCL_INLINE_HOT bool match(string_view path) const noexcept {
            return detail::glob_match(*_state, path);
        }

        // The pattern as it was given
        SGCL_INLINE_HOT const string& text() const noexcept {
            return _state->text;
        }

        // Whether it names one path only: no wildcard, no braces
        SGCL_INLINE_HOT bool is_literal() const noexcept {
            return _state->literal;
        }

    private:
        friend struct detail::GlobAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit glob_pattern(tracked_ptr<detail::GlobState> state) noexcept
        : _state(std::move(state)) {
        }

        SGCL_INLINE_HOT glob_pattern(sgcl::detail::FromWord, const tracked_ptr<detail::GlobState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::GlobState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::GlobState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::GlobState> _state;
    };

    namespace detail {
        struct GlobAccess {
            SGCL_INLINE_HOT static const GlobState& state(const glob_pattern& p) noexcept {
                return *p._state;
            }
        };

        // The entries of a directory as readdir gives them: the name (a view
        // into the stream's buffer, valid during the call) and whether it is
        // a directory, a link or something else; "." and ".." left out. A
        // directory that cannot be opened has none (Go and Python skip it):
        // the error of opendir given back, 0 when it opened
        enum class GlobType : uint8_t { other, directory, link, unknown };

        template<class F>
        int glob_each(const std::string& dir, F&& f) {
            DIR* d = ::opendir(dir.empty() ? "." : dir.c_str());
            if (!d) {
                return errno;
            }
            while (struct ::dirent* e = ::readdir(d)) {
                std::string_view name(e->d_name);
                if (name == "." || name == "..") {
                    continue;
                }
                GlobType t = e->d_type == DT_DIR ? GlobType::directory : e->d_type == DT_LNK ? GlobType::link
                           : e->d_type == DT_UNKNOWN ? GlobType::unknown : GlobType::other;
                f(name, t);
            }
            ::closedir(d);
            return 0;
        }

        // A directory a step of the glob's walk leads to: its path, its
        // type as the listing gave it, and whether it is to be checked for
        // a directory (stat) when its turn comes, as the step that found it
        // would have checked it just before going in
        struct GlobNext {
            std::string path;
            GlobType type;
            bool check;
        };

        // The run of `pending` a step left, and the component its
        // directories go on with
        struct GlobLevel {
            size_t next;
            size_t end;
            size_t p;
        };

        // The walk of one alternative: `dir` the path so far as the result
        // writes it ("" the working directory, "/" the root), `p` the next
        // component; matches added to `out`. The directories are listed
        // with readdir, the names matched where they lie, a path made only
        // for what matches or is walked into
        class GlobWalk {
        public:
            GlobWalk(const GlobAlternative& a, bool hidden, std::vector<std::string>& out) noexcept
            : _a(a), _hidden(hidden), _out(out) {
            }

            // The steps of the walk without recursion (DESIGN 545): a
            // step, a directory and a component of the pattern, leaves the
            // steps it leads to (the directories to go on in with the next
            // component) as a run of `pending`; a level of an explicit stack
            // takes them in turn, each step's own run before the next one
            // of its parent's, as a call a step made them. The depth is the
            // pattern's and the tree's, never the thread's stack's
            // The first path the system refused as too long (ENAMETOOLONG),
            // which ended the walk; "" when none
            const std::string& too_long() const noexcept {
                return _too_long;
            }

            SGCL_API void run();

        private:
            SGCL_API static std::string _join(const std::string& dir, std::string_view name);

            // A directory, a link to one (stat), or for a file system that
            // does not say, whatever stat says
            SGCL_API bool _is_dir(const std::string& path, GlobType t);

            // A directory itself, a link not followed (`**` walks into none)
            SGCL_API bool _is_real_dir(const std::string& path, GlobType t);

            // A path the system refused as too long (past PATH_MAX) that is
            // there: the walk ends, and glob fails naming it (DESIGN 550);
            // one with an element not there names nothing, as a shorter one
            // would not match (a literal pattern as a wildcard); any other
            // error of a path is the path skipped, as before
            SGCL_API void _refused(const std::string& path, int e);

            SGCL_API void _yield(std::string path, bool is_dir);

            // Every directory under `dir` ("**"), none hidden unless asked,
            // no link followed; files too when `files`, each with whether it
            // is a directory (a link to one counted, for a trailing "/")
            // A directory's listing is read whole and closed before the walk
            // goes into its subdirectories, so one directory stream is open
            // at a time whatever the depth (audit io-slog 17: a stream a
            // level, and past the limit of descriptors the deeper trees
            // were skipped without a word); the result is sorted after.
            // Without recursion (DESIGN 545): the places in `found` of the
            // subdirectories still to list, a run a directory, a level each
            // on an explicit stack; the same entries in the same order as a
            // call a directory had them
            SGCL_API void _descendants(const std::string& dir, std::vector<std::pair<std::string, bool>>& found, bool files);

            // One step: the directories it leads to appended to `pending`
            // as a run, a level for the next component (none: nothing more
            // to walk from here)
            SGCL_API void _step(const std::string& dir, size_t p, std::vector<GlobNext>& pending, Levels<GlobLevel>& levels);

            SGCL_API void _one_step(const std::string& dir, size_t p, std::vector<GlobNext>& pending);

            const GlobAlternative& _a;
            bool _hidden;
            std::vector<std::string>& _out;
            std::string _too_long;   // the first path the system refused as too long, "" when none
        };

        SGCL_API expected<vector<string>, error> glob_walk(const GlobState& s);
    }

    // The paths that match the pattern, from the working directory (or the
    // root, for a pattern that begins with "/"), as glob_pattern describes
    // them: sorted by their bytes, each once; a directory that cannot be
    // read is skipped, as Go's and Python's glob skip it.
    // errc::invalid_pattern for a malformed pattern
    SGCL_API expected<vector<string>, error> glob(string_view pattern, const glob_options& options = {}) noexcept;

    SGCL_API expected<vector<string>, error> glob(const glob_pattern& pattern) noexcept;

    // `glob(...)` on this thread, `co_await async_glob(...)` in a task, on
    // the blocking pool (the directories are read as files are)
    SGCL_API async::task<expected<vector<string>, error>> async_glob(const string& pattern, const glob_options& options = {}) noexcept;
}
