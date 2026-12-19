//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/io/detail/go_text.h>
#include <sgcl/io/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sgcl::inline v1::io {
    class flags;

    namespace detail {
        // A flag's text into its variable: nothing for a value taken, else
        // the reason as Go's flag package gives it ("parse error", "value
        // out of range", or the message of the type's own parse)
        using FlagSet = std::string (*)(void* target, std::string_view text);

        // One flag of a description: a node of a list shared by the
        // descriptions made from one another, the newest first
        struct FlagNode {
            tracked_ptr<FlagNode> prev;
            string name;
            string help;
            string type_name;      // UnquoteUsage's: "int", "string", "duration"...; empty for a bool
            string default_text;   // the variable's value when the flag was added
            string zero_text;      // the zero value's, for "(default ...)" left out
            bool boolean = false;
            bool quoted = false;   // a string's default, quoted
            void* target = nullptr;
            FlagSet set = nullptr;
            string short_name;     // a second name (flag_options)
            string env;            // the variable read for its default at parse
            bool required = false;
            bool list = false;     // a vector: set appends, clear empties it before a parse's first value
            void (*clear)(void* target) = nullptr;
        };

        // A subcommand: its name and its description, held by address
        struct CommandNode {
            tracked_ptr<CommandNode> prev;
            string name;
            flags* set = nullptr;
        };

        template<class T>
        concept FlagParsable = requires(const string& s) {
            { T::parse(s) };
        };

        SGCL_INLINE_HOT const char* go_number_reason(GoNumber r) noexcept {
            return r == GoNumber::range ? "value out of range" : "parse error";
        }

        // A variable of the types the flags read themselves: their text
        // read and written without a throw (a type's own parse and
        // to_string are the program's)
        template<class T>
        inline constexpr bool BuiltinFlag = std::is_arithmetic_v<T> || std::is_same_v<T, string> || std::is_same_v<T, duration>;

        template<class T>
        std::string flag_set(void* target, std::string_view text) noexcept(BuiltinFlag<T>) {
            T& v = *static_cast<T*>(target);
            if constexpr (std::is_same_v<T, bool>) {
                bool b;
                if (go_parse_bool(text, b) != GoNumber::ok) {
                    return "parse error";
                }
                v = b;
            } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
                int64_t n;
                auto r = go_parse_int(text, unsigned(sizeof(T) * 8), n);
                if (r != GoNumber::ok) {
                    return go_number_reason(r);
                }
                v = T(n);
            } else if constexpr (std::is_integral_v<T>) {
                uint64_t n;
                auto r = go_parse_uint(text, unsigned(sizeof(T) * 8), n);
                if (r != GoNumber::ok) {
                    return go_number_reason(r);
                }
                v = T(n);
            } else if constexpr (std::is_floating_point_v<T>) {
                double d;
                auto r = go_parse_float(text, d);
                if (r == GoNumber::ok && std::is_same_v<T, float> && std::isfinite(d) && std::abs(d) > double(std::numeric_limits<float>::max())) {
                    r = GoNumber::range;
                }
                if (r != GoNumber::ok) {
                    return go_number_reason(r);
                }
                v = T(d);
            } else if constexpr (std::is_same_v<T, string>) {
                v = string(text);
            } else if constexpr (std::is_same_v<T, duration>) {
                auto d = duration::parse(string(text));
                if (!d) {
                    return "parse error";   // Go's durationValue: errParse whatever ParseDuration said
                }
                v = *d;
            } else {
                auto p = T::parse(string(text));
                if (!p) {
                    auto m = p.error().message();
                    return std::string(m.data(), m.size());
                }
                v = T(*p);
            }
            return {};
        }

        template<class T>
        std::string flag_text(const T& v) noexcept(BuiltinFlag<T>) {
            if constexpr (std::is_same_v<T, bool>) {
                return v ? "true" : "false";
            } else if constexpr (std::is_integral_v<T>) {
                return std::to_string(v);
            } else if constexpr (std::is_floating_point_v<T>) {
                return go_format_float(double(v));
            } else if constexpr (std::is_same_v<T, string>) {
                return std::string(v.data(), v.size());
            } else if constexpr (requires { v.to_string(); }) {
                auto s = v.to_string();
                return std::string(s.data(), s.size());
            } else if constexpr (requires { to_string(v); }) {
                auto s = to_string(v);
                return std::string(s.data(), s.size());
            } else {
                return {};
            }
        }

        template<class T>
        const char* flag_type_name() noexcept {
            if constexpr (std::is_same_v<T, bool>) {
                return "";
            } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
                return "int";
            } else if constexpr (std::is_integral_v<T>) {
                return "uint";
            } else if constexpr (std::is_floating_point_v<T>) {
                return "float";
            } else if constexpr (std::is_same_v<T, string>) {
                return "string";
            } else if constexpr (std::is_same_v<T, duration>) {
                return "duration";
            } else {
                return "value";
            }
        }

        template<class T>
        concept FlagValue = std::is_same_v<T, bool> || std::is_integral_v<T> || std::is_floating_point_v<T>
            || std::is_same_v<T, string> || std::is_same_v<T, duration> || FlagParsable<T>;

        // A list's element appended: read into one of its own first, so that a
        // text refused leaves the list as it was
        template<class T>
        std::string flag_append(void* target, std::string_view text) noexcept(BuiltinFlag<T> && std::is_nothrow_default_constructible_v<T>) {
            T v{};
            if (auto why = flag_set<T>(&v, text); !why.empty()) {
                return why;
            }
            static_cast<vector<T>*>(target)->push_back(std::move(v));
            return {};
        }

        template<class T>
        void flag_clear(void* target) noexcept {
            static_cast<vector<T>*>(target)->clear();
        }

        // A list as Go's fmt prints a slice: "[a b]"
        template<class T>
        std::string flag_list_text(const vector<T>& v) noexcept(BuiltinFlag<T>) {
            std::string out = "[";
            for (size_t k = 0; k < v.size(); ++k) {
                if (k) {
                    out += ' ';
                }
                out += flag_text(v[k]);
            }
            out += ']';
            return out;
        }

        // The type's part of a flag's node: its name in the usage, its
        // default and zero as text, how its text is set
        template<class T>
        tracked_ptr<FlagNode> flag_node(T& target) {
            tracked_ptr<FlagNode> node = make_tracked<FlagNode>();
            node->type_name = string(flag_type_name<T>());
            node->default_text = string(flag_text(target));
            if constexpr (std::is_default_constructible_v<T>) {
                node->zero_text = string(flag_text(T{}));
            }
            node->boolean = std::is_same_v<T, bool>;
            node->quoted = std::is_same_v<T, string>;
            node->target = static_cast<void*>(&target);
            node->set = &flag_set<T>;
            return node;
        }

        template<class T>
        tracked_ptr<FlagNode> flag_list_node(vector<T>& target) {
            tracked_ptr<FlagNode> node = make_tracked<FlagNode>();
            const char* type = flag_type_name<T>();
            node->type_name = string(*type ? type : "bool");
            node->default_text = string(flag_list_text(target));
            node->zero_text = string("[]");
            node->target = static_cast<void*>(&target);
            node->set = &flag_append<T>;
            node->boolean = std::is_same_v<T, bool>;   // -x alone appends true
            node->list = true;
            node->clear = &flag_clear<T>;
            return node;
        }

        // A node of the type of the variable an io::flag holds
        template<class T>
        tracked_ptr<FlagNode> flag_node_of(void* target) {
            return flag_node(*static_cast<T*>(target));
        }

        template<class T>
        tracked_ptr<FlagNode> flag_list_node_of(void* target) {
            return flag_list_node(*static_cast<vector<T>*>(target));
        }

        // What a parse came to: taken, help asked for, or refused with
        // Go's text
        struct FlagOutcome {
            enum class kind : uint8_t { ok, help, failed } what = kind::ok;
            std::string message;
            const flags* who = nullptr;   // the description whose usage goes with it: a command's, or the one parsed
        };
    }

    // The shells completion_script writes for
    enum class completion_shell { bash, zsh, fish, powershell };

    namespace detail {
        // What the generated scripts and pages say of a description: its
        // flags sorted by name, its positional list, its commands (each
        // the same, recursively), as plain text
        struct FlagInfo {
            std::string name;
            std::string short_name;
            std::string help;
            std::string type;          // empty for a bool
            std::string default_text;  // empty when it is the zero value
            std::string env;
            bool required = false;
            bool list = false;
        };

        struct CommandInfo {
            std::string name;          // empty for the program itself
            std::string description;
            std::vector<FlagInfo> flags;
            std::string positional;    // the positional list's name, empty when none
            std::string positional_help;
            std::vector<CommandInfo> commands;
        };

        // A word for a shell's single quotes (bash, zsh: nothing is an
        // escape inside them)
        SGCL_API std::string completion_quote(std::string_view s) noexcept;

        // Whether a name is a word every shell here reads as it is: letters,
        // digits and _ - . / + of ASCII; another (a space, a quote, $, a
        // byte past ASCII) is quoted where a script puts it
        SGCL_API bool plain_word(std::string_view s) noexcept;

        // A name as a word of bash or zsh: as it is when plain, else quoted
        inline std::string shell_word(std::string_view s) noexcept {
            return plain_word(s) ? std::string(s) : completion_quote(s);
        }

        // A word for fish's single quotes, where \\ and \' are escapes: a
        // backslash doubled, a quote after one (audit io-rest 8: a help
        // ending in "C:\" turned the closing quote into \' and the rest of
        // the script into the string)
        SGCL_API std::string fish_quote(std::string_view s) noexcept;

        // A word for PowerShell's single quotes: its tokenizer takes the
        // typographic single quotes U+2018, U+2019, U+201A and U+201B for
        // ' too, so each of them is doubled as ' is (audit io-rest 8: a
        // help with "don’t" ended the string and ran the rest as code)
        SGCL_API std::string powershell_quote(std::string_view s) noexcept;

        // The first line of a help, its tabs and quotes plain, for a
        // description next to a completion
        SGCL_API std::string completion_help(std::string_view help) noexcept;

        // A name fit for a shell function: the program's name with every
        // byte but a letter, a digit and _ made _
        SGCL_API std::string completion_function(std::string_view program) noexcept;

        // Every description under the program's with its path of commands
        // (" serve", " serve run"), the program's first
        SGCL_API void completion_paths(const CommandInfo& c, const std::string& path, std::vector<pair<std::string, const CommandInfo*>>& out) noexcept;

        SGCL_API std::string flag_words(const CommandInfo& c) noexcept;

        SGCL_API std::string command_words(const CommandInfo& c) noexcept;

        // bash: the words before the cursor walked to the command they are
        // in (a value of a flag skipped), then its flags after a -, a file
        // after a flag that takes a value, else its commands (and files
        // where it takes positional arguments)
        SGCL_API std::string bash_completion(const CommandInfo& root, std::string_view program) noexcept;

        // zsh's: the same walk over $words, the candidates with their help
        // by _describe, files by _files
        SGCL_API std::string zsh_completion(const CommandInfo& root, std::string_view program) noexcept;

        // fish's: a complete line per flag and per command, under the
        // condition of the commands seen before it; -o, fish's single-dash
        // long option, as Go writes a flag
        SGCL_API std::string fish_completion(const CommandInfo& root, std::string_view program) noexcept;

        // PowerShell's: Register-ArgumentCompleter -Native, the words of
        // the command walked as bash's are, the candidates that begin with
        // the word as CompletionResult
        SGCL_API std::string powershell_completion(const CommandInfo& root, std::string_view program) noexcept;

        // roff of man(7): a text line escaped (a backslash as \e, a line
        // that begins with . or ' as \&)
        SGCL_API std::string roff(std::string_view t) noexcept;

        SGCL_API std::string upper(std::string_view t) noexcept;

        SGCL_API void man_flags(std::string& s, const CommandInfo& c) noexcept;

        // man(7): NAME, SYNOPSIS, DESCRIPTION, OPTIONS, the positional
        // arguments, COMMANDS with a section of each command's flags
        SGCL_API std::string man_page(const CommandInfo& root, std::string_view program, std::string_view date) noexcept;

        // Markdown: a cell's | and new lines made safe
        SGCL_API std::string md_cell(std::string_view t) noexcept;

        SGCL_API void md_section(std::string& s, const CommandInfo& c, const std::string& title, int level) noexcept;

        SGCL_API std::string markdown_page(const CommandInfo& root, std::string_view program) noexcept;
    }

    // What a flag may have beyond its name, its variable and its help
    struct flag_options {
        string short_name;        // a second name, one letter by convention: "p" beside "port" (-p 80, --p=80)
        string env;               // a variable of the environment whose value is the default when set and not empty
        bool required = false;    // the command line refused when neither it nor env gave the flag
    };

    // One flag as a value, for the forms that take a list of them
    // (io::parse_flags, the flags constructor): its name, the variable it
    // sets (a list: a vector of them), its help and its options
    class flag {
    public:
        template<class T>
            requires detail::FlagValue<T>
        SGCL_INLINE_HOT flag(const string& name, T& target, const string& help, const flag_options& options = {}) noexcept
        : _name(name), _help(help), _options(options), _target(static_cast<void*>(&target)), _make(&detail::flag_node_of<T>) {
        }

        template<class T>
            requires detail::FlagValue<T>
        SGCL_INLINE_HOT flag(const string& name, vector<T>& target, const string& help, const flag_options& options = {}) noexcept
        : _name(name), _help(help), _options(options), _target(static_cast<void*>(&target)), _make(&detail::flag_list_node_of<T>) {
        }

    private:
        friend class flags;

        string _name;
        string _help;
        flag_options _options;
        void* _target;
        tracked_ptr<detail::FlagNode> (*_make)(void* target);
    };

    // The command line of a program, as Go's flag package takes it: the
    // flags, each tied to a variable of the program by add, and parse,
    // which reads the arguments into them.
    //
    //   int port = 8080;
    //   bool verbose = false;
    //   io::flags f("serves the files of a directory");
    //   f.add("port", port, "the port to listen on");
    //   f.add("v", verbose, "log every request");
    //   f.parse(argc, argv);
    //
    // The syntax is Go's: -name, --name, -name=value, -name value (not for
    // a bool, whose -name is true and -name=false false); "--" ends the
    // flags, and so does the first argument that is not one ("-" alone
    // included); what follows goes to the positional list, or is an error
    // when the description has none. -h and -help, when no flag is
    // called so, print the usage. The values are read as Go's strconv
    // reads them (0x, 0o, 0b and underscores in integers; 1, t, T, TRUE
    // and the like for a bool; Go's durations), and the messages and the
    // usage are Go's to the byte. It holds the variables by address, and
    // they must outlive its parse; a copy has the flags added so far, so a
    // common set is copied and extended per command.
    //
    // Beyond Go, each taking effect only where it is used (a command line
    // Go takes means the same): a second name of a flag and the variable
    // of the environment that gives its default, or a flag required
    // (flag_options); combined one-letter bools (-vx, when no flag is
    // called vx); a list, a vector of values that every occurrence appends
    // to; subcommands, `prog [flags] serve [its flags] [its arguments]`,
    // each a description of its own held by address (add_command,
    // chosen); and the one-line forms over io::flag values.
    class flags {
    public:
        flags() noexcept = default;

        SGCL_INLINE_HOT explicit flags(const string& description) noexcept
        : _description(description) {
        }

        // The flags given at once: io::flags({{"port", port, "the port"}, ...})
        SGCL_API flags(std::initializer_list<flag> list);

        SGCL_API flags(const string& description, std::initializer_list<flag> list);

        // A flag tied to a variable: bool, an integer, a floating-point
        // number, string, duration, or a type with T::parse(const
        // string&). The variable's value now is the default the usage shows
        // A name that is empty, begins with - or holds = is
        // std::invalid_argument, and so is a name added twice (Go panics)
        template<class T>
            requires detail::FlagValue<T>
        SGCL_INLINE_HOT void add(const string& name, T& target, const string& help) {
            _link(name, help, flag_options(), detail::flag_node(target));
        }

        // The same with its options: a second name, the variable of the
        // environment that gives its default, required
        template<class T>
            requires detail::FlagValue<T>
        SGCL_INLINE_HOT void add(const string& name, T& target, const string& help, const flag_options& options) {
            _link(name, help, options, detail::flag_node(target));
        }

        // A list: every occurrence of the flag appends a value of T, the
        // first one of a parse replacing what the vector held (its default);
        // the environment's value is split at commas
        template<class T>
            requires detail::FlagValue<T>
        SGCL_INLINE_HOT void add(const string& name, vector<T>& target, const string& help, const flag_options& options = {}) {
            _link(name, help, options, detail::flag_list_node(target));
        }

        // A flag given as a value (io::flag)
        SGCL_INLINE_HOT void add(const flag& f) {
            _link(f._name, f._help, f._options, f._make(f._target));
        }

        // The arguments after the flags, into the vector, in order; the
        // usage lists them last, as "name..."
        SGCL_INLINE_HOT void positional(const string& name, vector<string>& target, const string& help) noexcept {
            _positional(name, target, help);
        }

        // A subcommand: the first argument after these flags that names it
        // hands the rest of the command line to `command`, a description of
        // its own (its flags, its positional list, its own commands), held
        // by address as the variables are; command.chosen() tells it was.
        // Its description is its line in the usage. A name that is empty or
        // begins with - , holds anything but letters, digits and _ - . / +
        // of ASCII, or is added twice, is std::invalid_argument
        SGCL_API void add_command(const string& name, flags& command);

        // Whether the last parse of the description this one was added to
        // chose it (a -h of it included); false for a description parsed on
        // its own
        SGCL_INLINE_HOT bool chosen() const noexcept {
            return _chosen;
        }

        // The program's command line: the variables set. -h prints the usage
        // on the standard error and ends the process with 0; a command line
        // the flags do not take prints Go's message and the usage there and
        // ends it with 2 (flag.ExitOnError). A command's -h and errors print
        // the command's usage
        SGCL_API void parse(int argc, char** argv) const;

        // The same with the arguments given (without the program's name),
        // nothing printed and the process left running: io::errc::
        // help_requested for -h, io::errc::invalid_argument with Go's
        // message as the error's path for a command line refused
        SGCL_API expected<void, error> parse(const vector<string>& args) const;

        // The usage parse prints: "Usage of <program>:" ("Usage of
        // <program> <command>:" for a command), the description, then the
        // flags as Go's PrintDefaults writes them, the positional arguments
        // and the commands last
        SGCL_API string usage() const noexcept;

        // A completion script for a shell, of the flags, the positional
        // arguments and the commands (cobra's, clap_complete's): bash's and
        // zsh's walk the words before the cursor to the command they are in
        // and offer its flags after a -, a file after a flag that takes a
        // value, its commands (and files where it takes arguments) else;
        // fish's and PowerShell's the same in their terms. Static: nothing
        // in it calls the program. The program's name is the base name of
        // argv[0] when not given
        SGCL_API string completion_script(completion_shell shell, string_view program = {}) const noexcept;

        // The manual page of the program, man(7) of section 1: NAME,
        // SYNOPSIS, DESCRIPTION, OPTIONS, ARGUMENTS, COMMANDS with a
        // section of each command's flags; `date` in its title line when
        // given
        string man_page(string_view program = {}, string_view date = {}) const noexcept {
            return string(detail::man_page(_info(), _program_name(program), date));
        }

        // The same as Markdown: a section per command, a table of its flags
        string markdown(string_view program = {}) const noexcept {
            return string(detail::markdown_page(_info(), _program_name(program)));
        }

    private:
        SGCL_API static std::string _program_name(std::string_view program) noexcept;

        // What the scripts and pages say of this description and its
        // commands, sorted by name
        SGCL_API detail::CommandInfo _info() const noexcept;

        SGCL_API static void _check_name(std::string_view n);

        SGCL_API void _link(const string& name, const string& help, const flag_options& options, tracked_ptr<detail::FlagNode> node);

        SGCL_API void _positional(const string& name, vector<string>& target, const string& help) noexcept;

        SGCL_API const detail::FlagNode* _find(std::string_view name) const noexcept;

        SGCL_API const detail::CommandNode* _find_command(std::string_view name) const noexcept;

        // Combined one-letter bools: -vx is -v -x when no flag is called
        // vx and every letter is a one-letter bool (a token Go refuses)
        SGCL_API bool _combined(std::string_view letters) const noexcept;

        // Go's FlagSet.Parse with parseOne, the arguments after the flags
        // into the positional list or to the command they name; the
        // environment applied after the command line, to the flags it did
        // not give, and the required flags checked last.
        //
        // The command line wins over the environment for a list as for a
        // value: the environment's values are read only for a flag the
        // command line left out (before, they were the list's first values
        // and the command line's were added to them: APP_TAG=a,b with
        // -tag c gave [a b c]), and a value of the environment that does
        // not parse fails only when it would be used (PORT=abc failed
        // -port 80; audit io-rest 3). After "--" every argument is a
        // positional one, a command's name too; a command's -h is its own
        // help whatever the parent requires, the parent's required flags
        // checked after the command parsed; chosen() of the commands
        // cleared first, so that a parse that fails leaves none chosen
        // (audit io-rest 7)
        SGCL_API detail::FlagOutcome _parse(const std::vector<std::string_view>& args) const;

        // "Usage of <program>:", the description, Go's PrintDefaults (the
        // flags by name; "  -name type", the help on the same line after a
        // tab for a one-letter bool, else on the next after four spaces and
        // a tab; a name in backquotes in the help as the type; the default
        // unless it is the type's zero, a string's quoted), the positional;
        // beyond Go: "-s, -name" for a second name, "type..." for a list,
        // "[$VAR]" and "(required)" after the help, the commands last
        SGCL_API std::string _usage(const std::string& program) const noexcept;

        string _description;
        tracked_ptr<detail::FlagNode> _last;
        tracked_ptr<detail::CommandNode> _commands;
        string _pos_name;
        string _pos_help;
        vector<string>* _pos_target = nullptr;
        string _path;          // " serve" for a command: the usage's header
        bool _chosen = false;  // the last parse of the parent chose it
    };

    // The one-line form: the program's command line read into the flags
    // given, as flags::parse(argc, argv) reads it (the usage and 0 after
    // -h, Go's message, the usage and 2 for a command line refused):
    //   io::parse_flags(argc, argv, {{"port", port, "the port"}, {"v", verbose, "verbose"}});
    SGCL_API void parse_flags(int argc, char** argv, std::initializer_list<flag> list, const string& description = {});
}
