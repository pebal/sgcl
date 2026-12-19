[sgcl](../../README.md) › [io](../README.md) › [flags](README.md)

# sgcl::io::flags::completion_script

```cpp
string completion_script(completion_shell shell, string_view program = {}) const noexcept;
```

Returns a script that teaches a shell to complete the program's command line, cobra's `GenBashCompletion` and
clap_complete's: the flags, the positional arguments and the commands of this description and of every command under it.
bash's and zsh's walk the words before the cursor to the command they are in (the value of a flag that takes one skipped
on the way) and offer that command's flags after a `-`, a file after a flag that takes a value, and its commands
otherwise, files too where it takes positional arguments; zsh's say each flag's and command's help beside it. fish's is
a `complete` line per flag and command under the condition of the commands seen; PowerShell's a
`Register-ArgumentCompleter`. A flag is offered in Go's form, `-name` (the parser takes `--name` as well). The script is
static: nothing in it calls the program, so it is written once, at install time. Every text is quoted as its shell
reads quotes: a help in fish with its backslashes and quotes escaped, in PowerShell with its typographic single quotes
(U+2018 to U+201B, which PowerShell takes for `'`) doubled. A command's name is a plain word
([add_command](add_command.md) refuses any other), so that no shell expands it.

| Shell | Where the script goes |
|---|---|
| bash | `source <(prog completion bash)` in `~/.bashrc`, or a file in `/usr/share/bash-completion/completions/` |
| zsh | a file named `_prog` in a directory of `$fpath`, before `compinit` |
| fish | `~/.config/fish/completions/prog.fish` |
| PowerShell | `prog completion powershell \| Out-String \| Invoke-Expression` in `$PROFILE` |

## Parameters

| Parameter | Description |
|---|---|
| `shell` | the shell ([completion_shell](../completion_shell.md)) |
| `program` | the program's name as the user types it; the base name of `argv[0]` when empty |

## Return value

The script.

## Complexity

Linear in the flags and commands, with a sort of their names; the script grows with the commands' depth.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    int port = 8080;
    bool verbose = false;
    io::flags cli("serves the files of a directory");
    cli.add("port", port, "the `port` to listen on");
    cli.add("v", verbose, "log every request");
    io::flags serve("serves once");
    cli.add_command("serve", serve);
    string script = cli.completion_script(io::completion_shell::bash, "serve-files");
    println("{}", script.as_string_view().find("complete -o default -F _serve_files serve-files") != std::string_view::npos);
}
```

Output:

```text
true
```

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main(int argc, char** argv) {
    string shell;
    io::flags completion("prints the shell's completion script");
    completion.add("shell", shell, "bash, zsh, fish or powershell");
    io::flags cli("a tool");
    cli.add_command("completion", completion);
    cli.parse(argc, argv);
    if (completion.chosen()) {
        io::completion_shell s = shell == "zsh" ? io::completion_shell::zsh
                               : shell == "fish" ? io::completion_shell::fish
                               : shell == "powershell" ? io::completion_shell::powershell
                                                       : io::completion_shell::bash;
        print("{}", cli.completion_script(s));
    }
}
```

## See also

- [man_page](man_page.md), [markdown](markdown.md): the same flags as pages
- [usage](usage.md): the text `-h` prints
- [sgcl::io::flags](README.md)
