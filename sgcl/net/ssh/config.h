//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The OpenSSH client's configuration, ssh_config(5): ~/.ssh/config read
// and a host resolved by it as `ssh -G host` resolves it, so that a tool
// built on ssh::client goes where the user's `ssh` goes. Host and Match
// blocks (Match all, host, originalhost, user, localuser, final;
// canonical and exec never match: no canonicalization, no command run),
// patterns with * and ? and negation, Include, the first value obtained
// winning, the % tokens and ~ expanded.
namespace sgcl::inline v1::net::ssh {
    // A host as the configuration resolves it: what client::connect takes
    // from it, and every other keyword's first value
    struct host_config {
        string host;                     // the name asked for (an alias of the configuration)
        string host_name;                // HostName, %h expanded, in lower case (as ssh); the name asked for when none
        string user;                     // User; the local user when none
        uint16_t port = 22;              // Port
        vector<string> identity_files;   // IdentityFile, in order, ~ and the % tokens expanded; empty: none set
        vector<string> proxy_jump;       // ProxyJump's hops, "[user@]host[:port]" in order; empty: none
        string proxy_command;            // ProxyCommand, %h %p %r %n expanded; empty: none
        vector<pair<string, string>> values;   // every keyword taken, in lower case, with its first value as written

        // The first value of another keyword ("ServerAliveInterval"), as
        // written; nullopt when the configuration sets none
        SGCL_API optional<string> value(string_view keyword) const noexcept;
    };

    namespace detail {
        // One line of a configuration as read: a keyword (lower case) and
        // its arguments, or a Host or Match line, or an Include's file read
        struct ConfigEntry {
            enum Kind : uint8_t { option, host, match, include } kind = option;
            string keyword;              // lower case
            vector<string> args;         // unquoted
            string raw;                  // the arguments as written, for host_config::values
            int line = 0;
            vector<tracked_ptr<ConfigEntry>> included;   // include: the entries of the files it names, in order
        };

        struct ConfigState;   // src/net/ssh/config_state.h (the library's alone)

        inline io::error config_error(const string& where, const std::string& what) noexcept {
            return net::detail::net_error(net::errc::invalid_ssh_config, "ssh config", string(std::string(where.as_string_view()) + ": " + what));
        }

        // config::resolve's refusal: invalid_ssh_config, operation "ssh
        // config", the name asked for (its first 64 bytes) and what passed its
        // limit ("the host name is longer than 1025 bytes")
        SGCL_API io::error resolve_error(std::string_view name, const char* what) noexcept;

        // ssh's argv_split: words split by blanks, a double-quoted word
        // with its blanks, a backslash escaping a quote, a backslash or a
        // blank; a word that starts with # ends the line. false: a quote
        // left open
        SGCL_API bool split_words(std::string_view s, vector<string>& out);

        SGCL_API expected<vector<tracked_ptr<ConfigEntry>>, io::error> parse_config(std::string_view text, std::string_view name, int depth);

        // The files an Include names: ~ expanded, relative to ~/.ssh, globbed, in order
        SGCL_API expected<vector<tracked_ptr<ConfigEntry>>, io::error> read_include(const vector<string>& args, const string& where, int depth);

        SGCL_API expected<vector<tracked_ptr<ConfigEntry>>, io::error> parse_config(std::string_view text, std::string_view name, int depth);

        // ssh's match_pattern: * any run, ? one character; `fold`: case not
        // counted (Match host and originalhost, ssh's match_hostname).
        // Backtracking to the last '*', nothing allocated, while the work it
        // goes over again stays within 4 a byte of the two; past it
        // glob_match_linear (fix-ssh-pattern: "*" + "a" x k + "b" against
        // "a" x n took k x n steps)
        SGCL_API bool glob_match(std::string_view s, std::string_view p, bool fold) noexcept;

        // The same answer, the parts between the '*' matched in place: the
        // first at the name's start, the last at its end, each other where it
        // first fits after the one before, looked for by its blocks of bytes
        // between '?' (Knuth, Morris and Pratt, one pass each); a part of
        // more than 64 blocks by a shift-and of its bits. Linear in the two
        // for parts of up to 64 blocks, the name's bytes times the part's
        // words of 64 bytes beyond; the part's tables allocated
        SGCL_API bool glob_match_linear(std::string_view s, std::string_view p, bool fold) noexcept;

        // The longest name a Host or Match pattern is matched against: 1025
        // bytes (NI_MAXHOST, a host name's room with its NUL; a user name is
        // shorter). A longer name is no host or user: it matches no pattern
        // but one that is exactly "*" (so that catch-all blocks still
        // apply), decided at once (list_match). It bounds what a pattern
        // costs (glob_match_linear: a part of more than 64 blocks between
        // '?' costs the name's bytes times the part's words of 64)
        inline constexpr size_t MaxPatternName = 1025;

        // A list of patterns: matched by a pattern and by no negated one.
        // A Host line's words are patterns each ("a,b" one pattern, as
        // ssh reads it); a Match argument is a comma list (`commas`)
        SGCL_API bool list_match(std::string_view s, const vector<string>& patterns, bool fold, bool commas = true) noexcept;

        struct Resolving {
            host_config out;
            bool have_host_name = false;
            bool have_user = false;
            bool have_port = false;
            bool have_proxy = false;   // ProxyJump or ProxyCommand: the first of them wins
            string local_user;
            string user_given;         // user@ of the name resolved
            // HostName with its %h expanded, once, when it is taken (Match host
            // reads it at each line); past MaxPatternName its expansion stops
            // a byte beyond: a name no pattern but "*" takes, refused by resolve
            string host_name_expanded;
        };

        SGCL_API bool taken(const Resolving& r, std::string_view k) noexcept;

        SGCL_API string current_host(const Resolving& r);

        SGCL_API bool match_line(const ConfigEntry& e, const Resolving& r);

        SGCL_API void take_option(const ConfigEntry& e, Resolving& r);

        SGCL_API void evaluate(const vector<tracked_ptr<ConfigEntry>>& entries, Resolving& r);

        // The bytes an IdentityFile may expand to (PATH_MAX of Linux, the
        // longest), a ProxyCommand (a shell line far longer than a proxy
        // command needs), and all the expansions of a resolve together: each
        // expansion stops a byte past its room, so that the work and the
        // memory of a resolve stay within these whatever the tokens multiply
        // (a %r of a long User, k times: k x |User|)
        inline constexpr size_t MaxExpandedPath = 4096;
        inline constexpr size_t MaxExpandedCommand = 16384;
        inline constexpr size_t MaxExpandedTotal = 65536;

        // The % tokens of ssh_config(5)'s TOKENS (the ones of the keywords
        // here) expanded into `out`, and a leading "~/" as home where `tilde`
        // (a file name: IdentityFile; ProxyCommand's "~" is the shell's, as
        // ssh -G leaves it); false when the expansion passes `room` bytes (it
        // stops a byte past it, the text read to there)
        SGCL_API bool expand_tokens(std::string_view s, const host_config& h, const string& local_user, const string& home, size_t room,
                                    bool tilde, std::string& out);
    }

    // A configuration of the OpenSSH client read: ~/.ssh/config by load(),
    // or a text. A handle of one word: copies share the lines read.
    class config {
    public:
        // None: every host as it is named, on port 22
        SGCL_API config();

        // The user's, ~/.ssh/config: an empty configuration when there is
        // none; the files of its Include lines read now
        // `load()` on this thread
        SGCL_API static expected<config, io::error> load();

        // A file of the program's; an error when it cannot be read
        SGCL_API static expected<config, io::error> load(string_view path);

        // A text in ssh_config's form, `name` what an error points at
        // ("config:3: Port is not a port"). net::errc::invalid_ssh_config
        // for a quote left open, a Host or Match without its argument, an
        // unknown criterion of Match, a keyword without a value, a Port
        // that is not one, an Include nested past 16; a keyword ssh does
        // not know is kept, as a value of its own
        SGCL_API static expected<config, io::error> parse(string_view text, string_view name = "config");

        // What `ssh -G host` resolves: the first value obtained of each
        // keyword through the Host and Match blocks that apply, then the
        // defaults (the name asked for, port 22, the local user) and the
        // tokens. "user@host" names the user, as on ssh's command line,
        // and wins over User. net::errc::invalid_ssh_config for a host
        // name or a user longer than 1025 bytes (detail::MaxPatternName),
        // an IdentityFile expanded past 4096 bytes, a ProxyCommand past
        // 16384, all the expansions together past 65536 (DESIGN 604)
        SGCL_API expected<host_config, io::error> resolve(string_view host) const;

    private:
        tracked_ptr<detail::ConfigState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::host_config) == 112);
    static_assert(alignof(sgcl::net::ssh::host_config) == 8);
    static_assert(sizeof(sgcl::net::ssh::config) == 8);
    static_assert(alignof(sgcl::net::ssh::config) == 8);
}
#endif
// ABI layout end
