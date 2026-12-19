//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/error.h>
#include <sgcl/io/detail/path.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <cerrno>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <ranges>
#include <string>
#include <string_view>
#include <fcntl.h>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>

namespace sgcl::inline v1::io::detail {
    // A text argument made into a string by the string's own constructor
    // from characters: a string, a literal or a character array, a
    // std::string_view, a text slice, a std::string, a C string (a type of
    // the program's that converts to a string may throw in its conversion)
    template<class S>
    inline constexpr bool PlainText = std::is_same_v<S, string> || sgcl::detail::TextArgument<S>
                                   || std::is_same_v<std::decay_t<S>, const char*> || std::is_same_v<std::decay_t<S>, char*>;
}

namespace sgcl::inline v1::io::path {
    // Paths as strings (path/filepath): lexical operations on the text
    // of a path in the platform's form ("/" on POSIX), touching the file
    // system only where the name says so (abs, glob). Nothing here
    // allocates a path type: a string in, a string out; a literal is a
    // string.

    inline constexpr char separator = '/';
    inline constexpr char list_separator = ':';

    namespace detail {
        // Whether clean would give the path back as it is: no empty
        // element (a repeated or trailing separator), no ".", and ".."
        // only at the start of a relative path; ".", "/" and ".." clean
        // too. Looked at element by element (find of the separator), not
        // byte by byte
        SGCL_API bool is_clean(std::string_view p) noexcept;
    }

    // The shortest equivalent: "." and ".." resolved, repeated
    // separators and a trailing one dropped, "" being "."; a path clean
    // already is given back as it is (the same string, no copy)
    SGCL_API string clean(const string& path) noexcept;

    namespace detail {
        // The cleaning of clean, in place over n > 0 bytes of a string
        // being made: the length of the cleaned path, at least 1 ("." for
        // nothing left); join's text cleaned where it was written
        SGCL_API size_t clean_in_place(char* b, size_t n) noexcept;
    }

    // The elements joined with the separator and cleaned; empty
    // elements skipped; a range of strings, or an initializer list. A
    // range that holds its strings (a vector, an initializer list: its
    // reference an lvalue of string) is measured first and its string made
    // once at that size, cleaned where it lies, the second walk cut at the
    // size the first measured; a range read once, one that makes its
    // strings when read (a views::transform: read once, not twice), or one
    // of texts that become strings, is gathered first
    template<class R>
    requires std::ranges::input_range<R> && std::convertible_to<std::ranges::range_reference_t<R>, const string&>
    string join(const R& elements) noexcept(std::ranges::contiguous_range<const R> && std::is_same_v<std::ranges::range_value_t<R>, string>) {
        if constexpr (std::ranges::forward_range<const R> && std::is_lvalue_reference_v<std::ranges::range_reference_t<const R&>>
                      && std::is_same_v<std::remove_cvref_t<std::ranges::range_reference_t<const R&>>, string>) {
            size_t bytes = 0;
            size_t count = 0;
            for (const string& e : elements) {
                bytes += e.size();
                count += !e.empty();
            }
            if (count == 0) {
                return string();
            }
            const size_t n = bytes + count - 1;
            return sgcl::detail::StringAccess::bounded<string>(n, [&](char* b) {
                // the second walk writes at most what the first measured (a
                // range breaking the equality it promises is cut there, as
                // string::join cuts it)
                size_t at = 0;
                for (const string& e : elements) {
                    if (e.empty() || at == n) {
                        continue;
                    }
                    if (at) {
                        b[at++] = separator;
                    }
                    const size_t k = std::min(e.size(), n - at);
                    sgcl::detail::copy_bytes(b + at, e.data(), k);
                    at += k;
                }
                return at == 0 ? 0 : detail::is_clean(std::string_view(b, at)) ? at : detail::clean_in_place(b, at);
            });
        } else {
            std::string out;
            for (const string& e : elements) {
                if (e.empty()) {
                    continue;
                }
                if (!out.empty()) {
                    out += separator;
                }
                out.append(e.data(), e.size());
            }
            if (out.empty()) {
                return string();
            }
            return clean(string(out));
        }
    }

    SGCL_INLINE_HOT string join(std::initializer_list<string> elements) noexcept {
        return join<std::initializer_list<string>>(elements);
    }

    namespace detail {
        // The parts joined with the separator and cleaned, empty ones
        // skipped (join's form of separate arguments)
        SGCL_API string join_views(span<const std::string_view> parts) noexcept;
    }

    // Separate texts, each read where it lies (a string, a literal, a
    // std::string, a text slice; a text built per call, a document node,
    // gives its .as_string() at the call: DESIGN 963)
    template<class... S>
    requires ((std::is_convertible_v<const S&, string_view> && !std::is_same_v<S, std::nullptr_t>) && ...)
    SGCL_INLINE_HOT string join(string_view first, const S&... rest) noexcept((std::is_nothrow_convertible_v<const S&, string_view> && ...)) {
        const std::string_view parts[] = {first, std::string_view(rest)...};
        return detail::join_views(span<const std::string_view>(parts));
    }

    // The last element ("" and "/" give themselves); everything but the
    // last element, cleaned; the extension from the last dot ("" when
    // none); the name without it. base, ext and stem return a piece of
    // the path, a slice of its owner, no copy (DESIGN 978): the string
    // form is the slice form over the whole string; a literal or a
    // std::string becomes a string at the call, which the result holds,
    // a view the copy the call spells, string(view) (DESIGN 985); an
    // empty result holds no owner. dir builds its text
    SGCL_API string_slice base(const string& path) noexcept;
    SGCL_API string_slice base(const string_slice& path) noexcept;

    namespace detail {
        // base's piece as a view of the text given, for a caller that
        // copies it into a string of its own (io::stat's file_info::name):
        // one string made, not one of the whole text and one of the piece
        SGCL_API std::string_view base_view(std::string_view path) noexcept;
    }

    SGCL_API string dir(string_view path) noexcept;

    SGCL_API string_slice ext(const string& path) noexcept;
    SGCL_API string_slice ext(const string_slice& path) noexcept;

    SGCL_API string_slice stem(const string& path) noexcept;
    SGCL_API string_slice stem(const string_slice& path) noexcept;

    // dir and base, as a pair: the directory with its trailing separator
    // as written, the file after it (Go's Split); two pieces of the path,
    // slices of its owner, no copy, as base's (DESIGN 978)
    SGCL_API pair<string_slice, string_slice> split(const string& path) noexcept;
    SGCL_API pair<string_slice, string_slice> split(const string_slice& path) noexcept;

    // The elements of a PATH-like list, empty ones skipped
    SGCL_API vector<string> split_list(string_view path_list) noexcept;

    SGCL_INLINE_HOT bool is_abs(string_view p) noexcept {
        return !p.empty() && p.front() == separator;
    }

    // Whether the name may be joined to a directory without leaving it
    // (Go's filepath.IsLocal): not empty, not absolute, no NUL, no '\',
    // and no ".." that climbs above its start once the name is taken
    // lexically ("a/../b" is local, "a/../.." is not). A name from outside
    // the program — an entry of an archive, the path of a request, which
    // may have been "..%2f" before it was decoded — is checked so
    SGCL_INLINE_HOT bool is_local(string_view name) noexcept {
        return io::detail::is_local_path(name);
    }

    // The name joined to the directory and cleaned, when it is local;
    // errc::insecure_path when it is not, nothing joined. The one guard
    // for a name from outside that becomes a file's path:
    //
    //     auto file = io::path::under("public", name);   // "public/a/b.txt", or the error for "../secret.txt"
    SGCL_API expected<string, error> under(string_view directory, string_view name) noexcept;

    // The absolute form: the working directory joined when relative,
    // cleaned
    SGCL_API expected<string, error> abs(const string& p) noexcept;

    // The path from base to target with ".." where needed, both cleaned
    // first; an error when it cannot be done lexically (one absolute,
    // the other relative)
    SGCL_API expected<string, error> rel(string_view base_path, string_view target) noexcept;

    namespace detail {
        // Whether every element of a path the system refuses whole as too
        // long (ENAMETOOLONG) is there. An element longer than NAME_MAX
        // cannot be there (the system refuses such a name too, ENAMETOOLONG,
        // whether or not a shorter one is). Then the parent asked by its
        // path, one open and one fstatat of the last element, when that
        // path is one the system takes (a directory just listed); else an
        // element at a time through descriptors, the directories opened in
        // turn (links followed, as a lookup follows them), the last element
        // looked at as it is (lstat). An element that is not there, or a
        // file where a directory is needed, is false: the path names
        // nothing, which a glob takes as no match (DESIGN 550: only a path
        // that is there and cannot be reached is the error). Any other
        // failure is true: the path may be there, and the error is not
        // passed over. `opens`, when given, counts the directories opened
        SGCL_API bool there_by_elements(std::string_view p, size_t* opens = nullptr) noexcept;

        // The longest path or name a pattern is matched against (path::match,
        // glob_pattern::match): 64 KiB, far above PATH_MAX on every system;
        // a longer subject is not a path and matches nothing, refused before
        // anything is read. It bounds what a pattern's alternatives may cost
        // together: each reads the subject at most once a run of its own
        // (1024 alternatives x 64 KiB, DESIGN 603)
        inline constexpr size_t MaxMatchSubject = size_t(64) << 10;

        // The '?' and classes of a part of an element between two '*' at
        // most: such a part is looked for in the name, and each one more is
        // a pass over it more (match_element_linear); valid_pattern
        // refuses an element with more
        inline constexpr size_t MaxSegmentWildcards = 64;

        // One element of a pattern against one of a name: the shell's
        // rules ('*' any run without a separator, '?' one character,
        // '[...]' a class with ranges and a leading '^' or '!' negation,
        // '\' escaping the next character), characters being UTF-8 code
        // points; nullopt for a malformed pattern. Backtracking to the last
        // '*', nothing allocated, while its work stays within 4 steps a
        // byte of the two; past that (a '*' before a long part that fails
        // at its end: |pattern| x |name| steps) match_element_linear
        SGCL_API optional<bool> match_element(std::string_view pat, std::string_view name) noexcept;

        // The same answer, the parts between the '*' matched in place: the
        // first at the name's start, the last at its end, each one between
        // where it first fits after the one before, its literals looked for
        // by Knuth, Morris and Pratt's search. Linear in the name and the
        // pattern times the '?' and classes of a part between two '*'
        // (MaxSegmentWildcards; nullopt past it, as for a malformed
        // pattern); the name's characters (4 bytes each) and the pattern's
        // allocated
        SGCL_API optional<bool> match_element_linear(std::string_view pat, std::string_view name) noexcept;

        // Whether the pattern is well formed: every '\\' escapes a
        // character, every class closes and its ranges are ordered, and no
        // part of an element between two '*' holds more than
        // MaxSegmentWildcards '?' and classes
        SGCL_API bool valid_pattern(std::string_view pat) noexcept;

        SGCL_INLINE_HOT bool has_meta(std::string_view s) noexcept {
            return s.find_first_of("*?[\\") != std::string_view::npos;
        }

        SGCL_API void glob_in(const string& dir, const string& pattern, vector<string>& out, string& refused) noexcept;

        // The paths matching pattern, whose directory part may hold
        // patterns itself: the directory part (its separators at the end
        // dropped) matched first, as a pattern of its own, down to a part
        // without meta characters or none, then each element after it in
        // the directories the one before it matched. Without recursion
        // (DESIGN 545): the elements split off the pattern's end in turn
        // into a vector, matched from the innermost out, so a pattern of
        // any number of elements takes memory, never the thread's stack.
        // A path the system refuses as too long (past PATH_MAX) ends the
        // walk in `refused` (DESIGN 550)
        SGCL_API void glob_walk(std::string_view pattern, vector<string>& out, string& refused) noexcept;

        // The matches of one element in a directory; a path the system
        // refuses as too long named in `refused`, any other error the
        // directory or the name skipped
        SGCL_API void glob_in(const string& dir, const string& pattern, vector<string>& out, string& refused) noexcept;
    }

    // Shell pattern matching on the whole name, element by element ('*'
    // and '?' never match a separator): '*' any run, '?' one character,
    // '[a-z]' a class, '[^a-z]' its negation, '\' an escape;
    // errc::invalid_pattern for a malformed pattern (and for an element
    // with more than 64 '?' and classes between two '*'); false for a name
    // longer than 64 KiB (detail::MaxMatchSubject), which is not a path.
    // Linear in the two, times those of an element
    SGCL_API expected<bool, error> match(string_view pattern_text, string_view name_text) noexcept;

    // The paths that match the pattern, sorted within each directory;
    // a directory that cannot be read is skipped; a pattern without
    // meta characters names the file if it exists
    SGCL_API expected<vector<string>, error> glob(string_view pattern) noexcept;

    // Separators converted to and from "/", the form of URLs and archives
    SGCL_INLINE_HOT string from_slash(const string& p) noexcept {
        return p;
    }

    SGCL_INLINE_HOT string to_slash(const string& p) noexcept {
        return p;
    }
}
