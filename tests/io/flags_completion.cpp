//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::flags' completion scripts and pages: the bash script run by bash
// (3.2, macOS's /bin/bash) with the words of a command line and its
// candidates read back; the zsh script parsed by zsh -n and run under a
// stub of compsys (_describe and _files print what they are given); fish's
// and PowerShell's (no shell here) and the man and Markdown pages by their
// text, the man page linted by mandoc. Audit io-rest 8: a help with a
// backslash or a typographic quote, a command's name with a quote and $( ),
// quoted as each shell reads quotes (bash run, zsh parsed, fish and
// PowerShell by their text).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>
#include <tests/common/temp_dir.h>

#include <string>
#include <vector>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
    using sgcl::vector;

    struct Cli {
        int port = 8080;
        bool verbose = false;
        string name = "srv";
        vector<string> tags;
        vector<string> files;
        io::flags root{"serves files"};
        io::flags serve{"serves the directory"};
        io::flags run{"runs once"};
        bool tls = false;
        string cert;
        int times = 1;

        Cli() {
            root.add("port", port, "the port to `listen` on", io::flag_options{.short_name = "p", .env = "APP_PORT"});
            root.add("v", verbose, "log every request");
            root.add("name", name, "the server's name");
            root.add("tag", tags, "a tag (repeat it)");
            root.positional("file", files, "the files to serve");
            serve.add("tls", tls, "serve TLS");
            serve.add("cert", cert, "the certificate's file", io::flag_options{.required = true});
            run.add("times", times, "how many times");
            serve.add_command("run", run);
            root.add_command("serve", serve);
        }
    };

    // A shell's output (bash, zsh: a command of io_capped::command, under
    // the query's cap)
    std::string run(io::command c) {
        io::buffer err;
        c.err = err;
        auto out = c.output();
        io_capped::dropped(c, io_capped::query_cap);
        EXPECT_TRUE(out) << (out ? "" : std::string(out.error().message().as_string_view())) << " " << std::string(err.text().as_string_view());
        return out ? std::string(out->as_string_view()) : std::string();
    }

    // The candidates bash's completion gives for the words, the last one
    // the word being completed
    std::string bash_complete(const std::string& script, const std::vector<std::string>& words, const std::string& dir) {
        auto path = io::path::join(string(dir + ".bash"));   // beside the directory, not among its files
        EXPECT_TRUE(io::write_file(path, string(script)));
        std::string array;
        for (auto& w : words) {
            array += " " + std::string(io::shell_quote(string(w)).as_string_view());
        }
        std::string code = "source " + std::string(io::shell_quote(path).as_string_view()) + "; cd " + std::string(io::shell_quote(string(dir)).as_string_view()) +
                           "; COMP_WORDS=(prog" + array + "); COMP_CWORD=" + std::to_string(words.size()) +
                           "; _prog; printf '%s\\n' \"${COMPREPLY[@]}\" | sort";
        return run(io_capped::command(io_capped::query_cap, "/bin/bash", "-c", string(code)));
    }
}

TEST(IoFlagsCompletion_Tests, Bash) {
    Cli cli;
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-completion-*").value();
    ASSERT_TRUE(io::write_file(io::path::join(dir, "data.txt"), "x"));
    std::string script(cli.root.completion_script(io::completion_shell::bash, "prog").as_string_view());
    EXPECT_NE(script.find("complete -o default -F _prog prog"), std::string::npos);
    std::string d(dir.as_string_view());
    EXPECT_EQ(bash_complete(script, {"-"}, d), "-name\n-p\n-port\n-tag\n-v\n");
    EXPECT_EQ(bash_complete(script, {"-p"}, d), "-p\n-port\n");
    EXPECT_EQ(bash_complete(script, {""}, d), "data.txt\nserve\n");   // a command, or a file: the program takes files
    EXPECT_EQ(bash_complete(script, {"se"}, d), "serve\n");
    EXPECT_EQ(bash_complete(script, {"serve", "-"}, d), "-cert\n-tls\n");
    EXPECT_EQ(bash_complete(script, {"serve", ""}, d), "run\n");   // serve takes no files
    EXPECT_EQ(bash_complete(script, {"serve", "-cert", ""}, d), "data.txt\n");   // a flag's value: a file
    EXPECT_EQ(bash_complete(script, {"-port", "80", "serve", "run", "-"}, d), "-times\n");   // the value skipped on the way
    EXPECT_EQ(bash_complete(script, {"-v", "serve", "-tls", "run", "-t"}, d), "-times\n");
    io::remove_all(dir);
    (void)io::remove(string(d + ".bash"));
}

TEST(IoFlagsCompletion_Tests, Zsh) {
    Cli cli;
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-completion-*").value();
    std::string script(cli.root.completion_script(io::completion_shell::zsh, "prog").as_string_view());
    EXPECT_EQ(script.substr(0, 14), "#compdef prog\n");
    auto path = io::path::join(dir, "_prog");
    ASSERT_TRUE(io::write_file(path, string(script)));
    io::command check = io_capped::command(io_capped::query_cap, "/bin/zsh", "-n", path);
    EXPECT_TRUE(check.run());
    io_capped::dropped(check, io_capped::query_cap);
    // compsys stubbed: what _describe and _files are given, printed
    auto complete = [&](const std::string& words) {
        std::string code = "_describe() { local -a items; items=(\"${(@P)4}\"); print -l -- \"$3\" \"${items[@]}\"; }; "
                           "_files() { print files; }; compdef() { :; }; source " +
                           std::string(io::shell_quote(path).as_string_view()) + "; words=(prog " + words + "); CURRENT=${#words}; _prog";
        return run(io_capped::command(io_capped::query_cap, "/bin/zsh", "-f", "-c", string(code)));
    };
    std::string top = complete("-");
    EXPECT_NE(top.find("-port:the port to listen on"), std::string::npos) << top;
    EXPECT_NE(top.find("-p:the port to listen on"), std::string::npos) << top;
    EXPECT_NE(top.find("-v:log every request"), std::string::npos) << top;
    std::string commands = complete("''");
    EXPECT_NE(commands.find("serve:serves the directory"), std::string::npos) << commands;
    EXPECT_NE(commands.find("files"), std::string::npos) << commands;
    std::string nested = complete("serve run -");
    EXPECT_NE(nested.find("-times:how many times"), std::string::npos) << nested;
    EXPECT_EQ(nested.find("-port"), std::string::npos) << nested;
    EXPECT_EQ(complete("serve -cert ''"), "files\n");
    io::remove_all(dir);
}

TEST(IoFlagsCompletion_Tests, FishAndPowerShell) {
    Cli cli;
    std::string fish(cli.root.completion_script(io::completion_shell::fish, "prog").as_string_view());
    EXPECT_NE(fish.find("complete -c prog -n 'not __fish_seen_subcommand_from serve' -o port -o p -r -F -d 'the port to listen on'"), std::string::npos) << fish;
    EXPECT_NE(fish.find("complete -c prog -n 'not __fish_seen_subcommand_from serve' -f -a serve -d 'serves the directory'"), std::string::npos) << fish;
    EXPECT_NE(fish.find("complete -c prog -n '__fish_seen_subcommand_from serve; and __fish_seen_subcommand_from run' -o times -r -F -d 'how many times'"), std::string::npos) << fish;
    EXPECT_NE(fish.find("-o v -d 'log every request'"), std::string::npos) << fish;   // a bool takes no value
    std::string ps(cli.root.completion_script(io::completion_shell::powershell, "prog").as_string_view());
    EXPECT_NE(ps.find("Register-ArgumentCompleter -Native -CommandName 'prog'"), std::string::npos);
    EXPECT_NE(ps.find("' serve' = @('run')"), std::string::npos) << ps;
    EXPECT_NE(ps.find("' serve run|-times' = 'how many times'"), std::string::npos) << ps;
    EXPECT_NE(ps.find("'' = @('-name', '--name', '-port', '--port', '-p', '--p', '-tag', '--tag')"), std::string::npos) << ps;
}

TEST(IoFlagsCompletion_Tests, AProgramWithoutAnything) {
    io::flags none;
    for (auto shell : {io::completion_shell::bash, io::completion_shell::zsh, io::completion_shell::fish, io::completion_shell::powershell}) {
        EXPECT_FALSE(none.completion_script(shell, "x").empty());
    }
    std::string script(none.completion_script(io::completion_shell::bash, "my-tool").as_string_view());
    EXPECT_NE(script.find("_my_tool()"), std::string::npos);   // a function's name of the program's
    EXPECT_NE(script.find("complete -o default -F _my_tool my-tool"), std::string::npos);
    // the program's name from argv[0] when not given
    std::string own(none.completion_script(io::completion_shell::bash).as_string_view());
    std::string program(io::path::base(io::args()[0]).as_string_view());
    EXPECT_NE(own.find("complete -o default -F " + io::detail::completion_function(program) + " " + program), std::string::npos) << own.substr(0, 200);
}

TEST(IoFlagsCompletion_Tests, ManPage) {
    Cli cli;
    std::string page(cli.root.man_page("prog", "2026-10-06").as_string_view());
    EXPECT_NE(page.find(".TH PROG 1 \"2026\\-10\\-06\"\n"), std::string::npos) << page;
    EXPECT_NE(page.find(".SH NAME\nprog \\- serves files\n"), std::string::npos) << page;
    EXPECT_NE(page.find("\\fB\\-port\\fR, \\fB\\-p\\fR \\fIlisten\\fR\nthe port to listen on (default 8080) [$APP_PORT]\n"), std::string::npos) << page;
    EXPECT_NE(page.find("\\fB\\-tag\\fR \\fIstring...\\fR"), std::string::npos) << page;
    EXPECT_NE(page.find(".SS \"prog serve\"\nserves the directory\n"), std::string::npos) << page;
    EXPECT_NE(page.find("the certificate's file (required)"), std::string::npos) << page;
    EXPECT_NE(page.find(".SS \"prog serve run\""), std::string::npos) << page;
    EXPECT_NE(page.find(".SH ARGUMENTS\n.TP\n\\fIfile\\fR...\nthe files to serve\n"), std::string::npos) << page;
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-man-*").value();
    auto path = io::path::join(dir, "prog.1");
    ASSERT_TRUE(io::write_file(path, string(page)));
    io::command lint = io_capped::command(io_capped::query_cap, "mandoc", "-T", "lint", "-W", "warning", path);
    io::buffer out;
    lint.out = out;
    lint.err = out;
    (void)lint.run();
    io_capped::dropped(lint, io_capped::query_cap);
    std::string findings(out.text().as_string_view());
    // mandoc's own complaints about a page without .Dd/.Os-less man(7) dates are style, not errors
    EXPECT_EQ(findings.find("ERROR"), std::string::npos) << findings;
    EXPECT_EQ(findings.find("UNSUPP"), std::string::npos) << findings;
    io::remove_all(dir);
    // a text that would be a roff request is escaped
    io::flags tricky(".TH dot\n'quote \\ back");
    std::string t(tricky.man_page("t").as_string_view());
    EXPECT_NE(t.find("\\&.TH dot\n\\&'quote \\e back"), std::string::npos) << t;
}

TEST(IoFlagsCompletion_Tests, Markdown) {
    Cli cli;
    std::string md(cli.root.markdown("prog").as_string_view());
    EXPECT_EQ(md.substr(0, 24), "# prog\n\nserves files\n\n``");
    EXPECT_NE(md.find("```\nprog [flags] <command> [file...]\n```"), std::string::npos) << md;
    EXPECT_NE(md.find("| `-port`, `-p` | `listen` | the port to listen on (default `8080`) [`$APP_PORT`] |"), std::string::npos) << md;
    EXPECT_NE(md.find("| `-v` |  | log every request |"), std::string::npos) << md;
    EXPECT_NE(md.find("| `serve` | serves the directory |"), std::string::npos) << md;
    EXPECT_NE(md.find("## prog serve\n"), std::string::npos) << md;
    EXPECT_NE(md.find("## prog serve run\n"), std::string::npos) << md;
    io::flags pipes("a | b");
    bool x = false;
    pipes.add("x", x, "this | that");
    EXPECT_NE(std::string(pipes.markdown("p").as_string_view()).find("this \\| that"), std::string::npos);
}


// Audit io-rest 8: fish's single quotes take \\ and \' as escapes (a help
// ending in "C:\" left the string open), PowerShell takes U+2018..U+201B
// for ' (a "don’t" ended the string). A command's name goes into words a
// shell expands (bash's compgen -W ran a $( ) in one at a TAB: final review
// of P27): add_command refuses a name that is not a plain word, and the
// plain ones complete at every level, the root's included
TEST(IoFlagsCompletion_Tests, QuotingOfHelpsAndNames) {
    int a = 0, b = 0, deep = 0;
    io::flags root("q");
    root.add("win", a, "a Windows path like C:\\");
    root.add("dont", b, "don’t ‘quote’ me ‚ ‛");
    io::flags odd("an odd name");
    odd.add("deep", deep, "it's deep");
    for (const char* bad : {"a\"b $(exit 7)", "$(touch x)", "a b", "`x`", "a;b", "zażółć", "a'b", "a\\b"}) {
        EXPECT_THROW(root.add_command(bad, odd), std::invalid_argument) << bad;
    }
    root.add_command("odd.cmd-2", odd);
    std::string fish(root.completion_script(io::completion_shell::fish, "prog").as_string_view());
    EXPECT_NE(fish.find("-d 'a Windows path like C:\\\\'\n"), std::string::npos) << fish;
    EXPECT_NE(fish.find("-n '__fish_seen_subcommand_from odd.cmd-2' -o deep -r -F -d 'it\\'s deep'\n"), std::string::npos) << fish;
    EXPECT_NE(fish.find("-n 'not __fish_seen_subcommand_from odd.cmd-2' -f -a odd.cmd-2 -d 'an odd name'\n"), std::string::npos) << fish;
    std::string ps(root.completion_script(io::completion_shell::powershell, "prog").as_string_view());
    EXPECT_NE(ps.find("'|-dont' = 'don’’t ‘‘quote’’ me ‚‚ ‛‛'\n"), std::string::npos) << ps;
    EXPECT_NE(ps.find("'|-win' = 'a Windows path like C:\\'\n"), std::string::npos) << ps;   // a backslash is nothing to PowerShell
    EXPECT_NE(ps.find("'' = @('odd.cmd-2')"), std::string::npos) << ps;
    // bash: sourced, the command offered at the root, walked into, its flags offered
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-completion-*").value();
    std::string d(dir.as_string_view());
    std::string bash(root.completion_script(io::completion_shell::bash, "prog").as_string_view());
    EXPECT_EQ(bash_complete(bash, {""}, d), "odd.cmd-2\n");   // the root's commands (the program takes no files)
    EXPECT_EQ(bash_complete(bash, {"od"}, d), "odd.cmd-2\n");
    EXPECT_EQ(bash_complete(bash, {"odd.cmd-2", "-"}, d), "-deep\n");
    EXPECT_EQ(bash_complete(bash, {"-"}, d), "-dont\n-win\n");
    // zsh: parsed
    std::string zsh(root.completion_script(io::completion_shell::zsh, "prog").as_string_view());
    auto path = io::path::join(dir, "_prog");
    ASSERT_TRUE(io::write_file(path, string(zsh)));
    io::command check = io_capped::command(io_capped::query_cap, "/bin/zsh", "-n", path);
    EXPECT_TRUE(check.run());
    io_capped::dropped(check, io_capped::query_cap);
    // a program's name with a line end: its comment line not broken (the
    // name escaped there; quoted where it is a word of the script)
    for (auto shell : {io::completion_shell::bash, io::completion_shell::zsh, io::completion_shell::fish, io::completion_shell::powershell}) {
        std::string named(root.completion_script(shell, "p\nrm -rf x").as_string_view());
        EXPECT_EQ(named.find("\nrm -rf x,"), std::string::npos) << named.substr(0, 120);
        EXPECT_EQ(named.find("\nrm -rf x\n"), std::string::npos) << named.substr(0, 120);
        EXPECT_NE(named.find("p\\x0Arm -rf x"), std::string::npos) << named.substr(0, 120);
    }
    // the quoters themselves
    EXPECT_EQ(io::detail::fish_quote("plain"), "'plain'");
    EXPECT_EQ(io::detail::fish_quote("a'b\\c"), "'a\\'b\\\\c'");
    EXPECT_EQ(io::detail::powershell_quote("it’s 'x'"), "'it’’s ''x'''");
    EXPECT_EQ(io::detail::powershell_quote(""), "''");
    EXPECT_EQ(io::detail::powershell_quote("\xe2\x80"), "'\xe2\x80'");   // a sequence cut short: as it is
    EXPECT_TRUE(io::detail::plain_word("serve-2.x/y+z_"));
    EXPECT_FALSE(io::detail::plain_word("a b"));
    EXPECT_FALSE(io::detail::plain_word(""));
    io::remove_all(dir);
    (void)io::remove(string(d + ".bash"));
}

#endif
