[sgcl](../../README.md) › [io](../README.md) › [flags](README.md)

# sgcl::io::flags::markdown

```cpp
string markdown(string_view program = {}) const noexcept;
```

Returns the program's command line as Markdown, cobra's `GenMarkdown`: a section per command (`# prog`, then `## prog
serve`, …), its description, its usage line in a block, a table of its flags (`| Flag | Value | Description |`, the
default, the variable of the environment and `(required)` in the description) and a table of its commands. A `|` in a
help is escaped, a new line made a space.

## Parameters

| Parameter | Description |
|---|---|
| `program` | the program's name; the base name of `argv[0]` when empty |

## Return value

The page.

## Complexity

Linear in the flags and commands.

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
    string page = cli.markdown("serve-files");
    std::string_view v = page.as_string_view();
    size_t table = v.find("| Flag");
    println("{}", v.substr(table, v.find("\n\n", table) - table));  // the table of the flags
}
```

Output:

```text
| Flag | Value | Description |
|---|---|---|
| `-port` | `port` | the port to listen on (default `8080`) |
| `-v` |  | log every request |
```

## See also

- [man_page](man_page.md)
- [completion_script](completion_script.md)
- [sgcl::io::flags](README.md)
