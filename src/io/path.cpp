//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/path.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/path.h>
#include <src/io/detail/c_text.h>
#include <src/io/element_match.h>
#include <sgcl/io/fs.h>   // lstat, read_dir: a simulated disk's glob
#include <src/io/simulated_disk_state.h>   // sim_disk_here

#include <algorithm>
#include <cerrno>
#include <climits>   // IWYU pragma: keep (NAME_MAX: <limits.h> declares it on Linux and under GCC, <sys/syslimits.h> here)
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io::path {
    namespace {
        // Where base, ext and stem lie in a path: the piece's start and
        // length (0: the empty result), found on the bytes alone, the
        // result made once from the argument (a string's piece or a
        // slice's: no slice of the whole made first)
        struct Piece {
            size_t pos;
            size_t n;
        };

        Piece ext_piece(std::string_view p) noexcept {
            for (size_t i = p.size(); i-- > 0 && p[i] != separator;) {
                if (p[i] == '.') {
                    return {i, p.size() - i};
                }
            }
            return {0, 0};
        }

        Piece base_piece(std::string_view p) noexcept {
            if (p.empty()) {
                return {0, 0};
            }
            size_t end = p.size();
            while (end > 1 && p[end - 1] == separator) {
                --end;
            }
            if (end == 1 && p[0] == separator) {
                return {0, 1};   // "/", the first byte's piece
            }
            const auto i = p.rfind(separator, end - 1);
            const size_t from = i == std::string_view::npos ? 0 : i + 1;
            return {from, end - from};
        }

        Piece stem_piece(std::string_view p) noexcept {
            const Piece b = base_piece(p);
            for (size_t i = b.n; i-- > 0;) {
                if (p[b.pos + i] == '.') {
                    return {b.pos, i};
                }
            }
            return b;
        }

        string_slice piece_of(const string& path, Piece k) noexcept {
            return k.n ? path.as_slice(k.pos, k.n) : string_slice();
        }

        string_slice piece_of(const string_slice& path, Piece k) noexcept {
            if (!k.n) {
                return string_slice();
            }
            string_slice r = path.first(k.pos + k.n);   // one slice made, narrowed in place
            r.remove_prefix(k.pos);
            return r;
        }
    }

    namespace detail {
        std::string_view base_view(std::string_view path) noexcept {
            const Piece k = base_piece(path);
            return path.substr(k.pos, k.n);
        }
    }

    string_slice ext(const string& path) noexcept {
        return piece_of(path, ext_piece(std::string_view(path)));
    }

    string_slice ext(const string_slice& path) noexcept {
        const Piece k = ext_piece(path.as_string_view());
        return k.n ? path.last(k.n) : string_slice();   // a piece that runs to the end
    }

    string_slice stem(const string& path) noexcept {
        return piece_of(path, stem_piece(std::string_view(path)));
    }

    string_slice stem(const string_slice& path) noexcept {
        return piece_of(path, stem_piece(path.as_string_view()));
    }

    string_slice base(const string& path) noexcept {
        return piece_of(path, base_piece(std::string_view(path)));
    }

    string_slice base(const string_slice& path) noexcept {
        return piece_of(path, base_piece(path.as_string_view()));
    }

    vector<string> split_list(string_view path_list) noexcept {
        std::string_view list(path_list);
        vector<string> out;
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t next = list.find(list_separator, pos);
            if (next == std::string_view::npos) {
                next = list.size();
            }
            if (next > pos) {
                out.push_back(string(list.substr(pos, next - pos)));
            }
            pos = next + 1;
        }
        return out;
    }

    namespace {
        // The path itself when it is clean, else its cleaned string, kept
        // in `keep` for the view
        std::string_view cleaned(std::string_view p, string& keep) noexcept {
            if (detail::is_clean(p)) {
                return p;
            }
            keep = clean(string(p));
            return keep.as_string_view();
        }
    }

    expected<string, error> rel(string_view base_path, string_view target) noexcept {
        string b, t;
        std::string_view bv = cleaned(base_path, b), tv = cleaned(target, t);
        if (bv == tv) {
            return string(".");
        }
        if (bv == ".") {
            bv = "";
        }
        if (tv == ".") {
            tv = "";
        }
        if (is_abs(bv) != is_abs(tv)) {
            return io::detail::fail(error(errc::invalid_path, "rel", string(target)));
        }
        // the common prefix of whole elements
        size_t bi = 0, ti = 0;
        for (;;) {
            size_t be = bv.find(separator, bi);
            size_t te = tv.find(separator, ti);
            if (be == std::string_view::npos) be = bv.size();
            if (te == std::string_view::npos) te = tv.size();
            if (bv.substr(bi, be - bi) != tv.substr(ti, te - ti)) {
                break;
            }
            bi = be < bv.size() ? be + 1 : be;
            ti = te < tv.size() ? te + 1 : te;
            if (bi >= bv.size() && ti >= tv.size()) {
                break;
            }
            if (bi >= bv.size() || ti >= tv.size()) {
                break;
            }
        }
        std::string_view brest = bi < bv.size() ? bv.substr(bi) : std::string_view();
        std::string_view trest = ti < tv.size() ? tv.substr(ti) : std::string_view();
        // a ".." left in the base past the common part (a cleaned path has
        // them only at its front) names a directory no lexical walk can
        // come back from: "../z" to "." is not "../..", as Go says
        if (brest == ".." || brest.starts_with("../")) {
            return io::detail::fail(error(errc::invalid_path, "rel", string(target)));
        }
        std::string out;
        if (!brest.empty()) {
            size_t ups = 1 + std::count(brest.begin(), brest.end(), separator);
            for (size_t i = 0; i < ups; ++i) {
                if (!out.empty()) {
                    out += separator;
                }
                out += "..";
            }
        }
        if (!trest.empty()) {
            if (!out.empty()) {
                out += separator;
            }
            out.append(trest.data(), trest.size());
        }
        return string(out);
    }

    expected<bool, error> match(string_view pattern_text, string_view name_text) noexcept {
        std::string_view pattern(pattern_text), name(name_text);
        if (!detail::valid_pattern(pattern)) {
            return io::detail::fail(error(errc::invalid_pattern, "match", string(pattern_text)));
        }
        if (name.size() > detail::MaxMatchSubject) {
            return false;   // not a path: nothing of it read
        }
        for (;;) {
            size_t pe = pattern.find(separator);
            size_t ne = name.find(separator);
            auto pel = pattern.substr(0, pe);
            auto nel = name.substr(0, ne);
            auto m = detail::match_element(pel, nel);
            if (!m) {
                return io::detail::fail(error(errc::invalid_pattern, "match", string(pattern_text)));
            }
            if (!*m) {
                return false;
            }
            if (pe == std::string_view::npos || ne == std::string_view::npos) {
                return pe == ne;
            }
            pattern.remove_prefix(pe + 1);
            name.remove_prefix(ne + 1);
        }
    }
}

namespace sgcl::inline v1::io::path {
    namespace detail {
        bool is_clean(std::string_view p) noexcept {
            if (p.empty()) {
                return false;
            }
            if (p == "." || p == "/") {
                return true;
            }
            const bool rooted = p.front() == separator;
            bool leading = !rooted;   // only ".." met so far, in a relative path
            size_t at = rooted ? 1 : 0;
            for (;;) {
                const size_t end = p.find(separator, at);
                const std::string_view e = p.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
                if (e.empty() || e == ".") {
                    return false;
                }
                if (e == "..") {
                    if (!leading) {
                        return false;
                    }
                } else {
                    leading = false;
                }
                if (end == std::string_view::npos) {
                    return true;
                }
                at = end + 1;
            }
        }
    }

    namespace detail {
        // What it writes never passes what it has read (an element is
        // copied to where the output stands, a separator or ".." written
        // only after a separator or two bytes it read), so the bytes are
        // their own output
        size_t clean_in_place(char* b, size_t n) noexcept {
            const bool rooted = b[0] == separator;
            size_t w = rooted ? 1 : 0;   // the output's end
            size_t r = w;                // the next byte to read
            size_t dotdot = w;           // the output may not shrink past here (a leading ".." or the root)
            while (r < n) {
                if (b[r] == separator) {
                    ++r;
                } else if (b[r] == '.' && (r + 1 == n || b[r + 1] == separator)) {
                    ++r;
                } else if (b[r] == '.' && b[r + 1] == '.' && (r + 2 == n || b[r + 2] == separator)) {
                    r += 2;
                    if (w > dotdot) {
                        // back up to the previous separator
                        size_t x = w - 1;
                        while (x > dotdot && b[x] != separator) {
                            --x;
                        }
                        w = x;
                    } else if (!rooted) {
                        if (w > 0) {
                            b[w++] = separator;
                        }
                        b[w++] = '.';
                        b[w++] = '.';
                        dotdot = w;
                    }
                } else {
                    if ((rooted && w != 1) || (!rooted && w > 0)) {
                        b[w++] = separator;
                    }
                    while (r < n && b[r] != separator) {
                        b[w++] = b[r++];
                    }
                }
            }
            if (w == 0) {
                b[0] = '.';
                w = 1;
            }
            return w;
        }
    }

    // A path that is clean already is given back; any other is made once,
    // at most its own length, and cleaned where it lies
    string clean(const string& path) noexcept {
        std::string_view p(path);
        if (detail::is_clean(p)) {
            return path;
        }
        if (p.empty()) {
            return string(".");
        }
        return sgcl::detail::StringAccess::bounded<string>(p.size(), [&](char* b) {
            sgcl::detail::copy_bytes(b, p.data(), p.size());
            return detail::clean_in_place(b, p.size());
        });
    }

    namespace detail {
        bool there_by_elements(std::string_view p, size_t* opens) noexcept {
            for (size_t at = 0; at < p.size();) {
                size_t end = p.find('/', at);
                if (end == std::string_view::npos) {
                    end = p.size();
                }
                if (end - at > NAME_MAX) {
                    return false;
                }
                at = end + 1;
            }
            auto missing = [](int e) {
                return e == ENOENT || e == ENOTDIR;
            };
            const size_t slash = p.rfind('/');
            if (slash != std::string_view::npos && slash + 1 < p.size()) {
                const std::string parent(slash == 0 ? std::string_view("/") : p.substr(0, slash));
                const std::string last(p.substr(slash + 1));
                if (opens) {
                    ++*opens;
                }
                const int fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (fd >= 0) {
                    struct ::stat st;
                    const bool there = ::fstatat(fd, last.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 || !missing(errno);
                    ::close(fd);
                    return there;
                }
                if (errno != ENAMETOOLONG) {
                    return !missing(errno);
                }
            }
            if (opens) {
                ++*opens;
            }
            int fd = ::open(!p.empty() && p[0] == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (fd < 0) {
                return true;
            }
            std::string name;
            bool there = true;
            size_t at = 0;
            for (;;) {
                while (at < p.size() && p[at] == '/') {
                    ++at;
                }
                if (at == p.size()) {
                    break;   // the last element a directory, opened ("a/b/")
                }
                size_t end = p.find('/', at);
                if (end == std::string_view::npos) {
                    end = p.size();
                }
                name.assign(p.substr(at, end - at));
                if (end == p.size()) {
                    struct ::stat st;
                    if (::fstatat(fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
                        there = !missing(errno);
                    }
                    break;
                }
                if (opens) {
                    ++*opens;
                }
                const int next = ::openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (next < 0) {
                    there = !missing(errno);
                    break;
                }
                ::close(fd);
                fd = next;
                at = end;
            }
            ::close(fd);
            return there;
        }

        bool ElementClasses::contains(uint32_t cls, uint32_t token) const noexcept {
            const ElementClass& k = classes[cls];
            bool in;
            if (token < 128) {
                in = ((k.ascii[token >> 6] >> (token & 63)) & 1) != 0;
            } else {
                const char32_t c = token >= ElementInvalidByte ? utf8::replacement : char32_t(token);
                // the last range beginning at or before c
                auto it = std::upper_bound(ranges.begin() + k.from, ranges.begin() + k.to, c,
                                           [](char32_t v, const std::pair<char32_t, char32_t>& r) { return v < r.first; });
                in = it != ranges.begin() + k.from && c <= (it - 1)->second;
            }
            return in != k.negate;
        }

        size_t element_class(std::string_view pat, size_t p, ElementClasses& out) {
            ElementClass k;
            size_t q = p + 1;
            if (q < pat.size() && (pat[q] == '^' || pat[q] == '!')) {
                k.negate = true;
                ++q;
            }
            const size_t first = out.ranges.size();
            auto one = [&](size_t& at) -> optional<char32_t> {
                if (pat[at] == '\\' && ++at >= pat.size()) {
                    return nullopt;
                }
                auto [cp, len] = utf8::decode(pat, at);
                at += len;
                return cp;
            };
            bool any = false;
            for (;;) {
                if (q >= pat.size()) {
                    out.ranges.resize(first);
                    return std::string_view::npos;
                }
                if (pat[q] == ']' && any) {
                    break;
                }
                auto lo = one(q);
                if (!lo) {
                    out.ranges.resize(first);
                    return std::string_view::npos;
                }
                char32_t hi = *lo;
                if (q + 1 < pat.size() && pat[q] == '-' && pat[q + 1] != ']') {
                    ++q;
                    auto h = one(q);
                    if (!h) {
                        out.ranges.resize(first);
                        return std::string_view::npos;
                    }
                    hi = *h;
                }
                if (*lo > hi) {
                    out.ranges.resize(first);
                    return std::string_view::npos;
                }
                // the code points below 128 into the set, a word's bits at once
                for (char32_t a = *lo; a <= hi && a < 128;) {
                    const char32_t b = std::min<char32_t>(hi, char32_t(a | 63));   // to the end of a's word
                    const uint64_t bits = (b - a == 63 ? ~uint64_t(0) : ((uint64_t(1) << (b - a + 1)) - 1)) << (a & 63);
                    k.ascii[a >> 6] |= bits;
                    a = b + 1;
                }
                if (hi >= 128) {
                    out.ranges.emplace_back(std::max<char32_t>(*lo, 128), hi);
                }
                any = true;
            }
            auto begin = out.ranges.begin() + first;
            std::sort(begin, out.ranges.end());
            if (begin != out.ranges.end()) {
                auto last = begin;   // merged in place: overlapping or touching ranges become one
                for (auto r = begin + 1; r != out.ranges.end(); ++r) {
                    if (r->first <= last->second + 1) {
                        last->second = std::max(last->second, r->second);
                    } else {
                        *++last = *r;
                    }
                }
                out.ranges.erase(last + 1, out.ranges.end());
            }
            k.from = uint32_t(first);
            k.to = uint32_t(out.ranges.size());
            out.classes.push_back(k);
            return q;
        }

        namespace {
            // The pattern read into atoms, its classes into `classes`, a run
            // of '*' one atom; false for a malformed one
            bool element_atoms(std::string_view pat, std::vector<ElementAtom>& atoms, ElementClasses& classes) {
                for (size_t p = 0; p < pat.size();) {
                    const char c = pat[p];
                    ElementAtom a;
                    if (c == '*') {
                        a.kind = ElementAtom::Star;
                        while (p < pat.size() && pat[p] == '*') {
                            ++p;
                        }
                    } else if (c == '?') {
                        a.kind = ElementAtom::Any;
                        ++p;
                    } else if (c == '[') {
                        const size_t end = element_class(pat, p, classes);
                        if (end == std::string_view::npos) {
                            return false;
                        }
                        a.kind = ElementAtom::Class;
                        a.token = uint32_t(classes.classes.size() - 1);
                        p = end + 1;
                    } else {
                        if (c == '\\' && ++p >= pat.size()) {
                            return false;
                        }
                        size_t len = 0;
                        a.token = element_token(pat, p, len);
                        p += len;
                    }
                    atoms.push_back(a);
                }
                return true;
            }

            SGCL_INLINE_HOT bool atom_matches(const ElementAtom& a, const ElementClasses& classes, uint32_t t) noexcept {
                switch (a.kind) {
                    case ElementAtom::Literal:
                        return a.token == t;
                    case ElementAtom::Class:
                        return classes.contains(a.token, t);
                    default:
                        return true;
                }
            }

            // Where the segment atoms[from, to) (no '*' among them) first
            // matches text[j, j + its length) with begin <= j and the end at
            // most `end`; npos where it does not. Each maximal block of
            // literals is looked for by Knuth, Morris and Pratt's search,
            // an iterator of its own that gives its next occurrence at or
            // after a place and never goes back; the place j moves to the
            // first one where every block occurs at its offset (a block that
            // occurs only later moves it there), and the classes are tested
            // there. The work: the text from `begin` to the match read once
            // by each block, and a test of each class at a place at most:
            // linear in the text times the segment's wildcards and classes,
            // which valid_pattern bounds (MaxSegmentWildcards). A segment
            // longer than the text left is not read
            size_t element_find(const std::vector<ElementAtom>& atoms, const ElementClasses& classes, size_t from, size_t to,
                                const std::vector<uint32_t>& text, size_t begin, size_t end) {
                constexpr size_t None = std::string_view::npos;
                const size_t m = to - from;
                if (begin + m > end) {
                    return None;
                }
                struct Block {
                    size_t offset;    // in the segment
                    size_t size;
                    size_t border;    // its table in `borders`, size + 1 entries
                    size_t at = 0;    // the next character of the text it reads
                    size_t state = 0;
                    size_t found = None;   // the last occurrence it gave
                };
                std::vector<Block> blocks;
                std::vector<size_t> tested;   // offsets of the classes in the segment
                std::vector<uint32_t> borders;
                for (size_t i = 0; i < m;) {
                    const ElementAtom& a = atoms[from + i];
                    if (a.kind != ElementAtom::Literal) {
                        if (a.kind == ElementAtom::Class) {
                            tested.push_back(i);
                        }
                        ++i;
                        continue;
                    }
                    size_t e = i;
                    while (e < m && atoms[from + e].kind == ElementAtom::Literal) {
                        ++e;
                    }
                    Block b{i, e - i, borders.size()};
                    borders.resize(borders.size() + b.size + 1, 0);
                    uint32_t* f = borders.data() + b.border;
                    for (size_t k = 1, q = 0; k < b.size; ++k) {
                        while (q > 0 && atoms[from + i + k].token != atoms[from + i + q].token) {
                            q = f[q];
                        }
                        if (atoms[from + i + k].token == atoms[from + i + q].token) {
                            ++q;
                        }
                        f[k + 1] = uint32_t(q);
                    }
                    blocks.push_back(b);
                    i = e;
                }
                // the first occurrence of block b at or after `place`
                auto next = [&](Block& b, size_t place) -> size_t {
                    if (b.found != None && b.found >= place) {
                        return b.found;
                    }
                    if (b.at < place) {
                        b.at = place;
                        b.state = 0;
                    }
                    const uint32_t* f = borders.data() + b.border;
                    const ElementAtom* blk = atoms.data() + from + b.offset;
                    while (b.at < end) {
                        const uint32_t t = text[b.at++];
                        while (b.state > 0 && blk[b.state].token != t) {
                            b.state = f[b.state];
                        }
                        if (blk[b.state].token == t) {
                            ++b.state;
                        }
                        if (b.state == b.size) {
                            b.found = b.at - b.size;
                            b.state = f[b.state];
                            if (b.found >= place) {
                                return b.found;
                            }
                        }
                    }
                    return None;
                };
                for (size_t j = begin; j + m <= end;) {
                    bool moved = false;
                    for (Block& b : blocks) {
                        const size_t s = next(b, j + b.offset);
                        if (s == None) {
                            return None;
                        }
                        if (s != j + b.offset) {
                            j = s - b.offset;
                            moved = true;
                            break;
                        }
                    }
                    if (moved) {
                        continue;
                    }
                    bool all = true;
                    for (size_t i : tested) {
                        if (!classes.contains(atoms[from + i].token, text[j + i])) {
                            all = false;
                            break;
                        }
                    }
                    if (all) {
                        return j;
                    }
                    ++j;
                }
                return None;
            }
        }

        optional<bool> element_match_atoms(const std::vector<ElementAtom>& atoms, const ElementClasses& classes, std::string_view name) {
            std::vector<uint32_t> text;
            text.reserve(name.size());
            for (size_t i = 0; i < name.size();) {
                size_t len = 0;
                text.push_back(element_token(name, i, len));
                i += len;
            }
            const size_t n = text.size();
            size_t first = 0;
            while (first < atoms.size() && atoms[first].kind != ElementAtom::Star) {
                ++first;
            }
            auto in_place = [&](size_t from, size_t to, size_t at) {
                for (size_t i = from; i < to; ++i) {
                    if (!atom_matches(atoms[i], classes, text[at + i - from])) {
                        return false;
                    }
                }
                return true;
            };
            if (first == atoms.size()) {
                return n == atoms.size() && in_place(0, n, 0);
            }
            size_t last = atoms.size();   // past the last '*'
            while (atoms[last - 1].kind != ElementAtom::Star) {
                --last;
            }
            const size_t tail = atoms.size() - last;
            if (first + tail > n || !in_place(0, first, 0) || !in_place(last, atoms.size(), n - tail)) {
                return false;
            }
            size_t at = first;
            const size_t end = n - tail;
            for (size_t i = first + 1; i < last;) {
                if (atoms[i].kind == ElementAtom::Star) {
                    ++i;
                    continue;
                }
                size_t e = i;
                size_t wild = 0;
                while (atoms[e].kind != ElementAtom::Star) {
                    wild += atoms[e].kind != ElementAtom::Literal;
                    ++e;
                }
                if (wild > MaxSegmentWildcards) {
                    return nullopt;   // valid_pattern refuses it
                }
                const size_t j = element_find(atoms, classes, i, e, text, at, end);
                if (j == std::string_view::npos) {
                    return false;
                }
                at = j + (e - i);
                i = e;
            }
            return true;
        }

        // The pattern's segments between its '*' matched in place: the
        // first at the name's start, the last at its end, each one between
        // them where it first fits after the one before (the leftmost place
        // never takes a match away from what follows, '*' taking any run).
        // Linear in the name and the pattern, times the wildcards of a
        // segment between two '*' (element_find); what match_element turns
        // to when its backtracking passes its share of work
        [[gnu::noinline, gnu::cold]] optional<bool> match_element_linear(std::string_view pat, std::string_view name) noexcept {
            std::vector<ElementAtom> atoms;
            ElementClasses classes;
            if (!element_atoms(pat, atoms, classes)) {
                return nullopt;
            }
            return element_match_atoms(atoms, classes, name);
        }

        namespace {
            // match_element's backtracking: 1 a match, 0 none, -1 a
            // malformed pattern, 2 past its share of work. Nothing called:
            // a leaf, which match_element calls in place
            SGCL_INLINE_HOT int element_backtrack(std::string_view pat, std::string_view name) noexcept {
            size_t p = 0, n = 0;
            size_t star_p = std::string_view::npos, star_n = 0;
            // the work the backtracking goes over again: at each return to
            // the last '*', the pattern's bytes it goes back over and the
            // class that failed; past this share it was going over the name
            // again and again (a '*' before a long part that fails at its
            // end: |pattern| x |name|), and the parts are matched in place
            // instead, linear (match_element_linear). Counted at a failure
            // only: a match that goes forward pays nothing
            const size_t share = 4 * (pat.size() + name.size()) + 64;
            size_t again = 0;
            while (n < name.size() || p < pat.size()) {
                if (p < pat.size()) {
                    char c = pat[p];
                    if (c == '*') {
                        star_p = ++p;
                        star_n = n;
                        continue;
                    }
                    if (n < name.size()) {
                        auto [nc, nl] = utf8::decode(name, n);
                        if (c == '?') {
                            ++p;
                            n += nl;
                            continue;
                        }
                        if (c == '[') {
                            size_t q = p + 1;
                            bool negate = false;
                            if (q < pat.size() && (pat[q] == '^' || pat[q] == '!')) {
                                negate = true;
                                ++q;
                            }
                            bool matched = false;
                            bool any = false;
                            for (;;) {
                                if (q >= pat.size()) {
                                    return -1;
                                }
                                if (pat[q] == ']' && any) {
                                    break;
                                }
                                auto range_end = [&](size_t& at) -> optional<char32_t> {
                                    if (pat[at] == '\\') {
                                        if (++at >= pat.size()) {
                                            return nullopt;
                                        }
                                    }
                                    auto [cp, len] = utf8::decode(pat, at);
                                    at += len;
                                    return cp;
                                };
                                auto lo = range_end(q);
                                if (!lo) {
                                    return -1;
                                }
                                char32_t hi = *lo;
                                if (q + 1 < pat.size() && pat[q] == '-' && pat[q + 1] != ']') {
                                    ++q;
                                    auto h = range_end(q);
                                    if (!h) {
                                        return -1;
                                    }
                                    hi = *h;
                                }
                                if (*lo > hi) {
                                    return -1;
                                }
                                if (*lo <= nc && nc <= hi) {
                                    matched = true;
                                }
                                any = true;
                            }
                            if (matched != negate) {
                                p = q + 1;
                                n += nl;
                                continue;
                            }
                            again += q - p;
                        } else {
                            if (c == '\\') {
                                if (++p >= pat.size()) {
                                    return -1;
                                }
                            }
                            auto [pc, pl] = utf8::decode(pat, p);
                            // An invalid byte decodes as U+FFFD on both sides:
                            // it matches only the same byte, not another one
                            if (pc == nc && pl == nl && (pc != utf8::replacement || pl != 1 || pat[p] == name[n])) {
                                p += pl;
                                n += nl;
                                continue;
                            }
                        }
                    }
                }
                if (star_p != std::string_view::npos && star_n < name.size()) {
                    again += p - star_p + 1;
                    if (again > share) {
                        return 2;
                    }
                    p = star_p;
                    star_n += utf8::decode(name, star_n).second;
                    n = star_n;
                    continue;
                }
                return 0;
            }
            return 1;
            }
        }

        optional<bool> match_element(std::string_view pat, std::string_view name) noexcept {
            const int r = element_backtrack(pat, name);
            if (r == 2) {
                return match_element_linear(pat, name);
            }
            if (r < 0) {
                return nullopt;
            }
            return r == 1;
        }

        bool valid_pattern(std::string_view pat) noexcept {
            for (size_t p = 0; p < pat.size();) {
                if (pat[p] == '\\') {
                    if (++p >= pat.size()) {
                        return false;
                    }
                    ++p;
                } else if (pat[p] == '[') {
                    size_t q = p + 1;
                    if (q < pat.size() && (pat[q] == '^' || pat[q] == '!')) {
                        ++q;
                    }
                    bool any = false;
                    for (;;) {
                        if (q >= pat.size()) {
                            return false;
                        }
                        if (pat[q] == ']' && any) {
                            break;
                        }
                        auto one = [&](size_t& at) -> optional<char32_t> {
                            if (pat[at] == '\\' && ++at >= pat.size()) {
                                return nullopt;
                            }
                            auto [cp, len] = utf8::decode(pat, at);
                            at += len;
                            return cp;
                        };
                        auto lo = one(q);
                        if (!lo) {
                            return false;
                        }
                        if (q + 1 < pat.size() && pat[q] == '-' && pat[q + 1] != ']') {
                            ++q;
                            auto hi = one(q);
                            if (!hi || *lo > *hi) {
                                return false;
                            }
                        }
                        any = true;
                    }
                    p = q + 1;
                } else {
                    ++p;
                }
            }
            // the '?' and classes of each part between two '*': more than
            // MaxSegmentWildcards needs two '*' and as many bytes more, so a
            // shorter pattern is not read again
            if (pat.size() <= MaxSegmentWildcards + 2) {
                return true;
            }
            bool star = false;    // a '*' before, in this element
            size_t wild = 0;      // '?' and classes since it
            for (size_t p = 0; p < pat.size(); ++p) {
                const char c = pat[p];
                if (c == '\\') {
                    ++p;
                } else if (c == '[') {
                    ++wild;
                    size_t q = p + 1;   // to its ']' (a well formed class, read above)
                    if (pat[q] == '^' || pat[q] == '!') {
                        ++q;
                    }
                    for (bool any = false; !(pat[q] == ']' && any); any = true) {
                        q += pat[q] == '\\' ? 2 : 1;
                    }
                    p = q;
                } else if (c == '?') {
                    ++wild;
                } else if (c == '*') {
                    if (star && wild > MaxSegmentWildcards) {
                        return false;
                    }
                    star = true;
                    wild = 0;
                } else if (c == separator) {
                    star = false;
                    wild = 0;
                }
            }
            return true;
        }

        void glob_walk(std::string_view pattern, vector<string>& out, string& refused) noexcept {
            vector<string> files;   // the elements split off, the pattern's last first
            std::string_view rest(pattern);
            std::string_view base;  // the directory the innermost element is matched in
            for (;;) {
                // split, on the view: the directory with its trailing
                // separators as written, the file after it
                const size_t i = rest.rfind(separator);
                std::string_view dv = i == std::string_view::npos ? std::string_view() : rest.substr(0, i + 1);
                files.push_back(string(i == std::string_view::npos ? rest : rest.substr(i + 1)));
                while (dv.size() > 1 && dv.back() == separator) {
                    dv.remove_suffix(1);
                }
                if (dv.empty() || !has_meta(dv)) {
                    base = dv;
                    break;
                }
                rest = dv;
            }
            vector<string> dirs;    // what the elements so far matched
            size_t k = files.size() - 1;
            glob_in(base.empty() ? string(".") : string(base), files[k], k == 0 ? out : dirs, refused);
            while (k-- > 0 && refused.empty()) {
                vector<string> next;
                for (auto& sub : dirs) {
                    glob_in(sub, files[k], k == 0 ? out : next, refused);
                    if (!refused.empty()) {
                        return;
                    }
                }
                dirs = std::move(next);
            }
        }

        namespace {
            // glob_in on the simulated disk in use (DESIGN 997): the name
            // looked at by io::lstat, the directory listed by io::read_dir,
            // both of which go to it, as the system's steps below do
            void glob_in_disk(const string& dir, const string& pattern, vector<string>& out) noexcept {
                if (!has_meta(pattern)) {
                    auto p = dir == "." && pattern.find(separator) == string::npos && !pattern.empty() ? pattern : join(dir, pattern);
                    if (io::lstat(p)) {
                        out.push_back(std::move(p));
                    }
                    return;
                }
                auto entries = io::read_dir(dir);
                if (!entries) {
                    return;
                }
                vector<string> names;
                for (const directory_entry& e : *entries) {
                    if (match_element(pattern, e.name).value_or(false)) {
                        names.push_back(dir == "." ? e.name : join(dir, e.name));
                    }
                }
                std::sort(names.begin(), names.end());
                for (auto& n : names) {
                    out.push_back(std::move(n));
                }
            }
        }

        void glob_in(const string& dir, const string& pattern, vector<string>& out, string& refused) noexcept {
            namespace fs = std::filesystem;
            if (io::detail::sim_disk_here()) [[unlikely]] {
                glob_in_disk(dir, pattern, out);
                return;
            }
            if (!has_meta(pattern)) {
                // the name itself, a link as it is (Go's Lstat): a link
                // whose target is gone is still a name that is there
                // (audit io-slog 17: exists followed it and left it out)
                auto p = dir == "." && pattern.find(separator) == string::npos && !pattern.empty() ? pattern : join(dir, pattern);
                error_code ec;
                if (fs::exists(fs::symlink_status(fs::path(p.str()), ec))) {
                    out.push_back(std::move(p));
                } else if (ec == std::errc::filename_too_long && there_by_elements(p.as_string_view())) {
                    refused = std::move(p);
                }
                return;
            }
            error_code ec;
            fs::directory_iterator it(fs::path(dir.str()), ec);
            if (ec) {
                if (ec == std::errc::filename_too_long && there_by_elements(dir.as_string_view())) {
                    refused = dir;
                }
                return;
            }
            // the names read before an error of the listing are kept, as
            // Go's Glob keeps what Readdirnames gave (audit io-slog 17:
            // every match of the directory was dropped)
            vector<string> names;
            for (; it != fs::directory_iterator(); it.increment(ec)) {
                if (ec) {
                    break;
                }
                string name(it->path().filename().native());
                if (match_element(pattern, name).value_or(false)) {
                    names.push_back(dir == "." ? name : join(dir, name));
                }
            }
            std::sort(names.begin(), names.end());
            for (auto& n : names) {
                out.push_back(std::move(n));
            }
        }
    }
}

namespace sgcl::inline v1::io::path {
    namespace detail {
        string join_views(span<const std::string_view> parts) noexcept {
            // the size once from the parts: their bytes and a separator
            // between two that are not empty; the string made at it, the
            // parts written in, cleaned where they lie, the rest given back
            size_t bytes = 0;
            size_t count = 0;
            for (const std::string_view e : parts) {
                bytes += e.size();
                count += !e.empty();
            }
            if (count == 0) {
                return string();
            }
            const size_t n = bytes + count - 1;
            return sgcl::detail::StringAccess::bounded<string>(n, [&](char* b) {
                size_t at = 0;
                for (const std::string_view e : parts) {
                    if (e.empty()) {
                        continue;
                    }
                    if (at) {
                        b[at++] = separator;
                    }
                    sgcl::detail::copy_bytes(b + at, e.data(), e.size());
                    at += e.size();
                }
                return is_clean(std::string_view(b, n)) ? n : clean_in_place(b, n);
            });
        }
    }

    string dir(string_view path) noexcept {
        std::string_view p(path);
        auto i = p.rfind(separator);
        if (i == std::string_view::npos) {
            return string(".");
        }
        return clean(string(p.substr(0, i + 1)));
    }

    pair<string_slice, string_slice> split(const string& path) noexcept {
        return split(path.as_slice());   // the whole string's slice: the same object, no copy
    }

    // Two pieces of the path's owner, no copy (DESIGN 978, 997 D3); an
    // empty piece holds no owner, as base's
    pair<string_slice, string_slice> split(const string_slice& path) noexcept {
        const std::string_view p = path.as_string_view();
        const size_t i = p.rfind(separator);
        const size_t cut = i == std::string_view::npos ? 0 : i + 1;
        return {cut ? path.first(cut) : string_slice(), cut < p.size() ? path.last(p.size() - cut) : string_slice()};
    }

    expected<string, error> under(string_view directory, string_view name) noexcept {
        if (!is_local(name)) {
            return io::detail::fail(error(errc::insecure_path, "under", string(name)));
        }
        return join(directory, name);
    }

    expected<string, error> abs(const string& p) noexcept {
        if (is_abs(p)) {
            return clean(p);
        }
        char buf[4096];
        if (!::getcwd(buf, sizeof buf)) {
            return io::detail::fail(last_error("getcwd"));
        }
        return join(string(buf), p);
    }

    expected<vector<string>, error> glob(string_view pattern) noexcept {
        if (io::detail::nul_inside(pattern)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("glob", pattern);
        }
        if (!detail::valid_pattern(std::string_view(pattern))) {
            return io::detail::fail(error(errc::invalid_pattern, "glob", string(pattern)));
        }
        vector<string> out;
        if (!pattern.empty()) {   // an empty name names no file
            string refused;
            detail::glob_walk(pattern, out, refused);
            if (!refused.empty()) {
                return io::detail::fail(error(error_code(ENAMETOOLONG, std::system_category()), "glob", refused));
            }
        }
        return out;
    }
}
