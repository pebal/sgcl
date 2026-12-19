//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/config.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/ssh/config.h>
#include <sgcl/io/file.h>
#include <sgcl/io/os.h>
#include <sgcl/io/glob.h>
#include <sgcl/io/user.h>
#include <src/net/ssh/config_state.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        bool split_words(std::string_view s, vector<string>& out) {
            size_t i = 0;
            const size_t n = s.size();
            for (;;) {
                while (i < n && (s[i] == ' ' || s[i] == '\t')) {
                    ++i;
                }
                if (i == n || s[i] == '#') {
                    return true;
                }
                std::string w;
                bool quoted = false;
                while (i < n) {
                    char c = s[i];
                    if (c == '\\' && i + 1 < n && (s[i + 1] == '"' || s[i + 1] == '\\' || s[i + 1] == ' ' || s[i + 1] == '\'')) {
                        w += s[i + 1];
                        i += 2;
                        continue;
                    }
                    if (c == '"') {
                        quoted = !quoted;
                        ++i;
                        continue;
                    }
                    if (!quoted && (c == ' ' || c == '\t')) {
                        break;
                    }
                    w += c;
                    ++i;
                }
                if (quoted) {
                    return false;
                }
                out.push_back(string(std::string_view(w)));
            }
        }

        namespace {
            // A line of a configuration as its entry (null for a blank line
            // or a comment), or why it does not read
            optional<io::error> config_line(std::string_view line, int number, std::string_view name, tracked_ptr<ConfigEntry>& entry) {
                entry = tracked_ptr<ConfigEntry>();
                size_t i = 0;
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
                    ++i;
                }
                if (i == line.size() || line[i] == '#') {
                    return nullopt;   // a blank line or a comment
                }
                size_t k = i;
                while (k < line.size() && line[k] != ' ' && line[k] != '\t' && line[k] != '=') {
                    ++k;
                }
                std::string keyword(line.substr(i, k - i));
                for (auto& c : keyword) {
                    c = char(std::tolower(uint8_t(c)));
                }
                while (k < line.size() && (line[k] == ' ' || line[k] == '\t')) {
                    ++k;
                }
                if (k < line.size() && line[k] == '=') {
                    ++k;
                    while (k < line.size() && (line[k] == ' ' || line[k] == '\t')) {
                        ++k;
                    }
                }
                std::string_view rest = line.substr(k);
                const string where = string(std::string(name) + ":" + std::to_string(number));
                tracked_ptr e = make_tracked<ConfigEntry>();
                e->keyword = string(std::string_view(keyword));
                e->line = number;
                if (!split_words(rest, e->args)) {
                    return config_error(where, "a quote left open");
                }
                std::string raw(rest);   // the value as written, without trailing blanks
                while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) {
                    raw.pop_back();
                }
                e->raw = string(std::string_view(raw));
                if (keyword == "host") {
                    if (e->args.empty()) {
                        return config_error(where, "Host without a pattern");
                    }
                    e->kind = ConfigEntry::host;
                } else if (keyword == "match") {
                    if (e->args.empty()) {
                        return config_error(where, "Match without a criterion");
                    }
                    // the criteria checked now: a name of ssh's and the arguments it takes
                    for (size_t j = 0; j < e->args.size(); ++j) {
                        std::string c(e->args[j].as_string_view());
                        if (!c.empty() && c.front() == '!') {
                            c.erase(0, 1);
                        }
                        for (auto& ch : c) {
                            ch = char(std::tolower(uint8_t(ch)));
                        }
                        if (c == "all" || c == "canonical" || c == "final") {
                            continue;
                        }
                        if (c == "host" || c == "originalhost" || c == "user" || c == "localuser" || c == "exec" || c == "localnetwork" || c == "tagged") {
                            if (j + 1 == e->args.size()) {
                                return config_error(where, "Match " + c + " without its argument");
                            }
                            ++j;
                            continue;
                        }
                        return config_error(where, "Match: unknown criterion \"" + c + "\"");
                    }
                    e->kind = ConfigEntry::match;
                } else if (keyword == "include") {
                    if (e->args.empty()) {
                        return config_error(where, "Include without a file");
                    }
                    e->kind = ConfigEntry::include;   // its files read by the walk
                } else {
                    if (e->args.empty()) {
                        return config_error(where, keyword + " without a value");
                    }
                    if (keyword == "port") {
                        std::string_view p = e->args[0].as_string_view();
                        unsigned v = 0;
                        bool ok = !p.empty() && p.size() <= 5;
                        for (char c : p) {
                            ok = ok && c >= '0' && c <= '9';
                            v = v * 10 + unsigned(c - '0');
                        }
                        if (!ok || v == 0 || v > 65535) {
                            return config_error(where, "Port is not a port");
                        }
                    }
                }
                entry = e;
                return nullopt;
            }

            // A file of the configuration being read, or an Include line
            // whose files are: a frame of config_walk, managed (it holds the
            // text and the entries read)
            struct ConfigOpen {
                bool include = false;
                // a file: its text (the walk's first file's is the caller's),
                // its name, the next line
                string text;
                string name;
                size_t at = 0;
                int number = 0;
                int depth = 0;                          // a file's; an Include's, its file's
                vector<tracked_ptr<ConfigEntry>> out;   // the entries read: a file's, an Include's files'
                // an Include: its line's entry, the next argument, the
                // files the last one matched and the next of them
                tracked_ptr<ConfigEntry> entry;
                string where;
                size_t arg = 0;
                vector<string> files;
                size_t file = 0;
            };

            // A configuration's entries and its Includes' files, at most 16
            // Includes deep as ssh's READCONF_MAX_DEPTH: a loop over the files
            // and Include lines open, not a call a level (DESIGN 545, 1213).
            // The walk starts at a file (text and name, the caller's) or at an
            // Include line's entry (first)
            expected<vector<tracked_ptr<ConfigEntry>>, io::error> config_walk(std::string_view text, std::string_view name, int depth, const tracked_ptr<ConfigEntry>& first, const string& first_where) {
                vector<ConfigOpen> open;
                open.push_back(ConfigOpen());
                if (first) {
                    open.back().include = true;
                    open.back().entry = first;
                    open.back().where = first_where;
                }
                open.back().depth = depth;
                optional<std::string> dot_ssh;   // ~/.ssh/, at the first Include
                optional<string> home;
                for (;;) {
                    ConfigOpen& o = open.back();
                    if (!o.include) {
                        const bool root = open.size() == 1;
                        const std::string_view t = root ? text : o.text.as_string_view();
                        if (o.at > t.size()) {
                            // the file read: its entries go to the Include that named it
                            vector<tracked_ptr<ConfigEntry>> got = std::move(o.out);
                            open.pop_back();
                            if (open.empty()) {
                                return got;
                            }
                            for (auto& x : got) {
                                open.back().out.push_back(x);
                            }
                            continue;
                        }
                        size_t end = t.find('\n', o.at);
                        std::string_view line = t.substr(o.at, end == std::string_view::npos ? std::string_view::npos : end - o.at);
                        o.at = end == std::string_view::npos ? t.size() + 1 : end + 1;
                        ++o.number;
                        if (!line.empty() && line.back() == '\r') {
                            line.remove_suffix(1);
                        }
                        tracked_ptr<ConfigEntry> e;
                        if (auto bad = config_line(line, o.number, root ? name : o.name.as_string_view(), e)) {
                            return unexpected(*bad);
                        }
                        if (!e) {
                            continue;
                        }
                        if (e->kind != ConfigEntry::include) {
                            o.out.push_back(e);
                            continue;
                        }
                        const int at_depth = o.depth;
                        string where = string(std::string(root ? name : o.name.as_string_view()) + ":" + std::to_string(o.number));
                        open.push_back(ConfigOpen());   // o is not used again
                        open.back().include = true;
                        open.back().entry = e;
                        open.back().where = where;
                        open.back().depth = at_depth;
                        continue;
                    }
                    // an Include: its files in order, each read by a frame of its own
                    if (o.depth > 16) {
                        return unexpected(config_error(o.where, "Include nested too deep"));
                    }
                    if (o.file < o.files.size()) {
                        const string f = o.files[o.file++];
                        auto read = io::read_text(f);
                        if (!read) {
                            continue;
                        }
                        const int at_depth = o.depth + 1;
                        open.push_back(ConfigOpen());   // o is not used again
                        open.back().text = *read;
                        open.back().name = f;
                        open.back().depth = at_depth;
                        continue;
                    }
                    if (o.arg < o.entry->args.size()) {
                        if (!dot_ssh) {
                            if (auto h = io::home_dir()) {
                                home = *h;
                            }
                            dot_ssh = home ? std::string(home->as_string_view()) + "/.ssh/" : std::string("./");
                        }
                        std::string p(o.entry->args[o.arg++].as_string_view());
                        if (p.starts_with("~/") && home) {
                            p = std::string(home->as_string_view()) + p.substr(1);
                        } else if (p.empty() || p.front() != '/') {
                            p = *dot_ssh + p;
                        }
                        auto files = io::glob(string(std::string_view(p)), io::glob_options());
                        o.files = files ? *files : vector<string>();   // no match: nothing included, as ssh
                        o.file = 0;
                        continue;
                    }
                    // the Include read: its entries under its line's entry
                    vector<tracked_ptr<ConfigEntry>> got = std::move(o.out);
                    tracked_ptr<ConfigEntry> e = o.entry;
                    open.pop_back();
                    e->included = std::move(got);
                    if (open.empty()) {
                        return e->included;
                    }
                    open.back().out.push_back(e);
                }
            }
        }

        expected<vector<tracked_ptr<ConfigEntry>>, io::error> read_include(const vector<string>& args, const string& where, int depth) {
            tracked_ptr e = make_tracked<ConfigEntry>();
            e->kind = ConfigEntry::include;
            e->args = args;
            return config_walk(std::string_view(), std::string_view(), depth, e, where);
        }

        expected<vector<tracked_ptr<ConfigEntry>>, io::error> parse_config(std::string_view text, std::string_view name, int depth) {
            return config_walk(text, name, depth, tracked_ptr<ConfigEntry>(), string());
        }

        // An Include's entries are evaluated in its place (its own Host and
        // Match lines, the block's state after it as before): a loop over
        // the Includes open, not a call a level, 17 deep at most (the walk's
        // limit)
        void evaluate(const vector<tracked_ptr<ConfigEntry>>& entries, Resolving& r) {
            struct Open {
                const vector<tracked_ptr<ConfigEntry>>* entries;   // an entry's of the caller's: they live for the call
                size_t next;
                bool active;
            };
            sgcl::detail::SmallVector<Open, 8> open;
            open.push_back({&entries, 0, true});
            while (!open.empty()) {
                Open& o = open[open.size() - 1];
                if (o.next == o.entries->size()) {
                    open.resize(open.size() - 1);
                    continue;
                }
                const ConfigEntry& e = *(*o.entries)[o.next++];
                switch (e.kind) {
                    case ConfigEntry::host:
                        o.active = list_match(r.out.host.as_string_view(), e.args, false, false);   // as typed, case counted (ssh's match_pattern)
                        break;
                    case ConfigEntry::match:
                        o.active = match_line(e, r);
                        break;
                    case ConfigEntry::include:
                        if (o.active) {
                            open.push_back({&e.included, 0, true});
                        }
                        break;
                    case ConfigEntry::option:
                        if (o.active) {
                            take_option(e, r);
                        }
                        break;
                }
            }
        }

        namespace {
            SGCL_INLINE_HOT uint8_t fold_byte(char c, bool fold) noexcept {
                return fold ? uint8_t(std::tolower(uint8_t(c))) : uint8_t(c);
            }

            // Where the part p (no '*' in it; '?' any one byte) first
            // matches s[j, j + |p|) with begin <= j and the end at most
            // `end`; npos where it does not. A part longer than what is left
            // is not read. Up to 64 blocks of bytes other than '?': each
            // block an iterator of Knuth, Morris and Pratt's search that
            // never goes back, the place moved to where every block occurs
            // at its offset: the text read once by each block. More blocks:
            // the shift-and of the part's bits, a word of them for 64 bytes
            // of the part at each byte of the text
            size_t match_part_find(std::string_view s, std::string_view p, bool fold, size_t begin, size_t end) {
                constexpr size_t None = std::string_view::npos;
                const size_t m = p.size();
                if (begin + m > end) {
                    return None;
                }
                struct Block {
                    size_t offset;
                    size_t size;
                    size_t border;   // its table in `borders`, size + 1 entries
                    size_t at = 0;
                    size_t state = 0;
                    size_t found = None;
                };
                std::vector<Block> blocks;
                for (size_t i = 0; i < m && blocks.size() <= 64;) {
                    if (p[i] == '?') {
                        ++i;
                        continue;
                    }
                    size_t e = i;
                    while (e < m && p[e] != '?') {
                        ++e;
                    }
                    blocks.push_back(Block{i, e - i, 0});
                    i = e;
                }
                if (blocks.size() > 64) {
                    const size_t words = (m + 63) / 64;
                    std::vector<uint64_t> masks(256 * words, 0), any(words, 0), d(words, 0);
                    for (size_t i = 0; i < m; ++i) {
                        if (p[i] == '?') {
                            any[i / 64] |= uint64_t(1) << (i % 64);
                        } else {
                            masks[fold_byte(p[i], fold) * words + i / 64] |= uint64_t(1) << (i % 64);
                        }
                    }
                    for (size_t b = 0; b < 256; ++b) {
                        for (size_t w = 0; w < words; ++w) {
                            masks[b * words + w] |= any[w];
                        }
                    }
                    const uint64_t last = uint64_t(1) << ((m - 1) % 64);
                    for (size_t x = begin; x < end; ++x) {
                        const uint64_t* mask = masks.data() + fold_byte(s[x], fold) * words;
                        uint64_t carry = 1;   // a match may begin at x
                        for (size_t w = 0; w < words; ++w) {
                            const uint64_t next = d[w] >> 63;
                            d[w] = ((d[w] << 1) | carry) & mask[w];
                            carry = next;
                        }
                        if (d[words - 1] & last) {
                            return x + 1 - m;
                        }
                    }
                    return None;
                }
                std::vector<uint32_t> borders;
                for (Block& b : blocks) {
                    b.border = borders.size();
                    borders.resize(borders.size() + b.size + 1, 0);
                    uint32_t* f = borders.data() + b.border;
                    const char* q = p.data() + b.offset;
                    for (size_t k = 1, j = 0; k < b.size; ++k) {
                        while (j > 0 && fold_byte(q[k], fold) != fold_byte(q[j], fold)) {
                            j = f[j];
                        }
                        if (fold_byte(q[k], fold) == fold_byte(q[j], fold)) {
                            ++j;
                        }
                        f[k + 1] = uint32_t(j);
                    }
                }
                auto next = [&](Block& b, size_t place) -> size_t {
                    if (b.found != None && b.found >= place) {
                        return b.found;
                    }
                    if (b.at < place) {
                        b.at = place;
                        b.state = 0;
                    }
                    const uint32_t* f = borders.data() + b.border;
                    const char* q = p.data() + b.offset;
                    while (b.at < end) {
                        const uint8_t t = fold_byte(s[b.at++], fold);
                        while (b.state > 0 && fold_byte(q[b.state], fold) != t) {
                            b.state = f[b.state];
                        }
                        if (fold_byte(q[b.state], fold) == t) {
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
                        const size_t at = next(b, j + b.offset);
                        if (at == None) {
                            return None;
                        }
                        if (at != j + b.offset) {
                            j = at - b.offset;
                            moved = true;
                            break;
                        }
                    }
                    if (!moved) {
                        return j;   // the '?' take any byte
                    }
                }
                return None;
            }
        }

        bool glob_match_linear(std::string_view s, std::string_view p, bool fold) noexcept {
            auto in_place = [&](std::string_view part, size_t at) {
                for (size_t i = 0; i < part.size(); ++i) {
                    if (part[i] != '?' && fold_byte(part[i], fold) != fold_byte(s[at + i], fold)) {
                        return false;
                    }
                }
                return true;
            };
            const size_t first = p.find('*');
            if (first == std::string_view::npos) {
                return p.size() == s.size() && in_place(p, 0);
            }
            const size_t last = p.rfind('*');
            const std::string_view head = p.substr(0, first), tail = p.substr(last + 1);
            if (head.size() + tail.size() > s.size() || !in_place(head, 0) || !in_place(tail, s.size() - tail.size())) {
                return false;
            }
            size_t at = head.size();
            const size_t end = s.size() - tail.size();
            for (size_t i = first + 1; i < last;) {
                if (p[i] == '*') {
                    ++i;
                    continue;
                }
                const size_t e = p.find('*', i);
                const size_t j = match_part_find(s, p.substr(i, e - i), fold, at, end);
                if (j == std::string_view::npos) {
                    return false;
                }
                at = j + (e - i);
                i = e;
            }
            return true;
        }

        bool glob_match(std::string_view s, std::string_view p, bool fold) noexcept {
            size_t si = 0, pi = 0, star = std::string_view::npos, back = 0;
            auto eq = [fold](char a, char b) {
                return fold ? std::tolower(uint8_t(a)) == std::tolower(uint8_t(b)) : a == b;
            };
            // the work gone over again at each return to the last '*' (the
            // pattern's bytes since it); past this share the backtracking
            // was going over the name again and again ("*" + "a" x k + "b"
            // against "a" x n: k x n), and the parts between the '*' are
            // matched in place instead (glob_match_linear). Counted at a
            // return only: a match that goes forward pays nothing
            const size_t share = 4 * (s.size() + p.size()) + 64;
            size_t again = 0;
            while (si < s.size()) {
                if (pi < p.size() && (p[pi] == '?' || (p[pi] != '*' && eq(p[pi], s[si])))) {
                    ++si;
                    ++pi;
                } else if (pi < p.size() && p[pi] == '*') {
                    star = pi++;
                    back = si;
                } else if (star != std::string_view::npos) {
                    again += pi - star;
                    if (again > share) {
                        return glob_match_linear(s, p, fold);
                    }
                    pi = star + 1;
                    si = ++back;
                } else {
                    return false;
                }
            }
            while (pi < p.size() && p[pi] == '*') {
                ++pi;
            }
            return pi == p.size();
        }

        bool list_match(std::string_view s, const vector<string>& patterns, bool fold, bool commas) noexcept {
            // a name past MaxPatternName is no host or user: only "*" takes it
            // (catch-all blocks still apply), nothing of it read
            const bool overlong = s.size() > MaxPatternName;
            auto matches = [&](std::string_view p) noexcept {
                return overlong ? p == "*" : glob_match(s, p, fold);
            };
            bool any = false;
            for (auto& word : patterns) {
                std::string_view w = word.as_string_view();
                size_t at = 0;
                while (at <= w.size()) {
                    size_t c = commas ? w.find(',', at) : std::string_view::npos;
                    std::string_view p = w.substr(at, c == std::string_view::npos ? std::string_view::npos : c - at);
                    at = c == std::string_view::npos ? w.size() + 1 : c + 1;
                    if (p.empty()) {
                        continue;
                    }
                    if (p.front() == '!') {
                        if (matches(p.substr(1))) {
                            return false;
                        }
                    } else if (matches(p)) {
                        any = true;
                    }
                }
            }
            return any;
        }

        // HostName's %h (the name asked for) and %% expanded, stopped a byte
        // past MaxPatternName: no name is longer, and a HostName of k "%h"
        // made k x |name| bytes, once a Match host line before (review of
        // fix-ssh-pattern)
        static string expand_host_name(std::string_view h, std::string_view host) {
            std::string out;
            for (size_t i = 0; i < h.size() && out.size() <= MaxPatternName; ++i) {
                if (h[i] == '%' && i + 1 < h.size()) {
                    if (h[i + 1] == 'h') {
                        out.append(host.substr(0, MaxPatternName + 1 - std::min(out.size(), MaxPatternName + 1)));
                        ++i;
                        continue;
                    }
                    if (h[i + 1] == '%') {
                        out += '%';
                        ++i;
                        continue;
                    }
                }
                out += h[i];
            }
            if (out.size() > MaxPatternName + 1) {
                out.resize(MaxPatternName + 1);
            }
            return string(std::string_view(out));
        }

        io::error resolve_error(std::string_view name, const char* what) noexcept {
            const std::string shown(name.substr(0, std::min<size_t>(name.size(), 64)));   // a long name is not quoted whole
            return net::detail::net_error(net::errc::invalid_ssh_config, "ssh config", string(shown + (name.size() > 64 ? "...: " : ": ") + what));
        }

        string current_host(const Resolving& r) {
            return r.have_host_name ? r.host_name_expanded : r.out.host;
        }

        bool match_line(const ConfigEntry& e, const Resolving& r) {
            const vector<string>& a = e.args;
            for (size_t j = 0; j < a.size(); ++j) {
                std::string c(a[j].as_string_view());
                bool negate = false;
                if (!c.empty() && c.front() == '!') {
                    negate = true;
                    c.erase(0, 1);
                }
                for (auto& ch : c) {
                    ch = char(std::tolower(uint8_t(ch)));
                }
                bool m;
                if (c == "all") {
                    m = true;
                } else if (c == "final") {
                    m = true;    // the one pass here is the final one
                } else if (c == "canonical") {
                    m = false;   // no canonicalization
                } else {
                    const vector<string> arg = {a[j + 1]};
                    ++j;
                    if (c == "host") {
                        m = list_match(current_host(r).as_string_view(), arg, true);
                    } else if (c == "originalhost") {
                        m = list_match(r.out.host.as_string_view(), arg, true);
                    } else if (c == "user") {
                        string u = r.have_user ? r.out.user : (r.user_given.empty() ? r.local_user : r.user_given);
                        m = list_match(u.as_string_view(), arg, false);
                    } else if (c == "localuser") {
                        m = list_match(r.local_user.as_string_view(), arg, false);
                    } else {
                        m = false;   // exec (no command run), localnetwork, tagged
                    }
                }
                if (m == negate) {
                    return false;
                }
            }
            return true;
        }

        void take_option(const ConfigEntry& e, Resolving& r) {
            std::string_view k = e.keyword.as_string_view();
            if (k == "identityfile") {
                r.out.identity_files.push_back(e.args[0]);   // every one, in order (expanded at the end)
            } else if (k == "hostname") {
                if (!r.have_host_name) {
                    r.out.host_name = e.args[0];
                    r.host_name_expanded = expand_host_name(e.args[0].as_string_view(), r.out.host.as_string_view());   // once a resolve
                    r.have_host_name = true;
                }
            } else if (k == "user") {
                if (!r.have_user) {
                    r.out.user = e.args[0];
                    r.have_user = true;
                }
            } else if (k == "port") {
                if (!r.have_port) {
                    r.out.port = uint16_t(std::stoul(std::string(e.args[0].as_string_view())));
                    r.have_port = true;
                }
            } else if (k == "proxyjump") {
                if (!r.have_proxy) {
                    r.have_proxy = true;
                    if (e.args[0] != "none") {
                        std::string_view v = e.args[0].as_string_view();
                        size_t at = 0;
                        while (at <= v.size()) {
                            size_t c = v.find(',', at);
                            std::string_view hop = v.substr(at, c == std::string_view::npos ? std::string_view::npos : c - at);
                            at = c == std::string_view::npos ? v.size() + 1 : c + 1;
                            if (hop.starts_with("ssh://")) {
                                hop.remove_prefix(6);
                            }
                            if (!hop.empty()) {
                                r.out.proxy_jump.push_back(string(hop));
                            }
                        }
                    }
                }
            } else if (k == "proxycommand") {
                if (!r.have_proxy) {
                    r.have_proxy = true;
                    if (e.raw != "none") {
                        r.out.proxy_command = e.raw;
                    }
                }
            }
            if (!taken(r, k)) {
                r.out.values.push_back(pair<string, string>(e.keyword, e.raw));
            }
        }


        bool expand_tokens(std::string_view s, const host_config& h, const string& local_user, const string& home, size_t room,
                           bool tilde, std::string& out) {
            out.clear();
            // each piece put in at most to a byte past the room: the work and
            // the memory stay within it whatever the tokens multiply
            auto put = [&](std::string_view v) {
                out.append(v.substr(0, room + 1 - std::min(out.size(), room + 1)));
            };
            // the text's tokens; "~/" first: home in its place, its own %
            // read as tokens too (as the tilde was expanded before the tokens)
            auto scan = [&](std::string_view text) {
                for (size_t i = 0; i < text.size() && out.size() <= room; ++i) {
                    if (text[i] != '%' || i + 1 == text.size()) {
                        out += text[i];
                        continue;
                    }
                    char t = text[++i];
                    switch (t) {
                        case '%': out += '%'; break;
                        case 'h': put(h.host_name.as_string_view()); break;
                        case 'n':
                        case 'k': put(h.host.as_string_view()); break;
                        case 'p': put(std::to_string(h.port)); break;
                        case 'r': put(h.user.as_string_view()); break;
                        case 'u': put(local_user.as_string_view()); break;
                        case 'd': put(home.as_string_view()); break;
                        case 'i': put(std::to_string(io::uid())); break;   // the run's machine's account in a run (DESIGN 1585)
                        case 'l':
                        case 'L': {
                            char name[256] = {};
                            if (net::detail::run_hostname(name, sizeof name - 1) == 0) {
                                std::string_view v(name);
                                put(t == 'L' ? v.substr(0, v.find('.')) : v);
                            }
                            break;
                        }
                        default:
                            out += '%';
                            out += t;
                    }
                }
            };
            if (tilde && s.starts_with("~/")) {
                scan(home.as_string_view());
                scan(s.substr(1));
            } else {
                scan(s);
            }
            return out.size() <= room;
        }
    }

    config::config()
    : _s(make_tracked<detail::ConfigState>()) {
    }

    expected<config, io::error> config::parse(string_view text, string_view name) {
        auto e = detail::parse_config(text, name, 0);
        if (!e) {
            return unexpected(e.error());
        }
        config c;
        c._s->entries = std::move(*e);
        return c;
    }

    auto config::resolve(string_view host) const -> expected<host_config, io::error> {
            detail::Resolving r;
            auto u = io::getenv("USER");
            r.local_user = u ? *u : string();
            std::string_view h = host;
            if (auto at = h.rfind('@'); at != std::string_view::npos) {
                r.user_given = string(h.substr(0, at));
                h = h.substr(at + 1);
            }
            r.out.host = string(h);
            if (!r.user_given.empty()) {
                r.out.user = r.user_given;
                r.have_user = true;
            }
            detail::evaluate(_s->entries, r);
            host_config& out = r.out;
            std::string hn(detail::current_host(r).as_string_view());
            if (hn.size() > detail::MaxPatternName) {
                return unexpected(detail::resolve_error(host, "the host name is longer than 1025 bytes"));
            }
            for (auto& ch : hn) {
                ch = char(std::tolower(uint8_t(ch)));   // as ssh: the name it goes to in lower case
            }
            out.host_name = string(std::string_view(hn));
            if (!r.have_user) {
                out.user = r.local_user;
            }
            if (out.user.size() > detail::MaxPatternName) {
                return unexpected(detail::resolve_error(host, "the user is longer than 1025 bytes"));
            }
            auto home_dir = io::home_dir();
            const string home = home_dir ? *home_dir : string();
            // every expansion within its own room and all of them within
            // MaxExpandedTotal: a resolve writes at most that many bytes
            size_t left = detail::MaxExpandedTotal;
            std::string expanded;
            auto expand = [&](string& value, size_t own, bool tilde, const char* what) -> optional<io::error> {
                const size_t room = std::min(own, left);
                if (!detail::expand_tokens(value.as_string_view(), out, r.local_user, home, room, tilde, expanded)) {
                    return detail::resolve_error(host, room < own ? "the expanded values pass 65536 bytes together" : what);
                }
                left -= expanded.size();
                value = string(std::string_view(expanded));
                return nullopt;
            };
            for (auto& f : out.identity_files) {
                if (auto e = expand(f, detail::MaxExpandedPath, true, "an IdentityFile expands past 4096 bytes")) {
                    return unexpected(*e);
                }
            }
            if (!out.proxy_command.empty()) {
                if (auto e = expand(out.proxy_command, detail::MaxExpandedCommand, false, "the ProxyCommand expands past 16384 bytes")) {
                    return unexpected(*e);
                }
            }
            return out;
        }
}

namespace sgcl::inline v1::net::ssh {
    auto host_config::value(string_view keyword) const noexcept -> optional<string> {
        std::string k(keyword);
        for (auto& c : k) {
            c = char(std::tolower(uint8_t(c)));
        }
        for (auto& v : values) {
            if (v.first.as_string_view() == std::string_view(k)) {
                return v.second;
            }
        }
        return nullopt;
    }

    namespace detail {
        bool taken(const Resolving& r, std::string_view k) noexcept {
            for (auto& v : r.out.values) {
                if (v.first.as_string_view() == k) {
                    return true;
                }
            }
            return false;
        }
    }

    expected<config, io::error> config::load() {
        auto home = io::home_dir();
        if (!home) {
            return config();
        }
        string path = string(std::string(home->as_string_view()) + "/.ssh/config");
        auto text = io::read_text(path);
        if (!text) {
            if (text.error().code() == std::errc::no_such_file_or_directory) {
                return config();
            }
            return unexpected(text.error());
        }
        return parse(*text, path);
    }

    expected<config, io::error> config::load(string_view path) {
        auto text = io::read_text(path);
        if (!text) {
            return unexpected(text.error());
        }
        return parse(*text, path);
    }
}
