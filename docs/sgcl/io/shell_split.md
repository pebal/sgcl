[sgcl](../README.md) › [io](README.md)

# sgcl::io::shell_split

```cpp
#include <sgcl/io/shell.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<vector<string>, error> shell_split(string_view text) noexcept;
}
```

Splits a line of text into arguments as a POSIX shell splits a command: what a command line in a configuration
file needs to become a [command](command/README.md). Words are separated by blanks (space, tab, new line). Outside
quotes a backslash takes the next character as it is, and a backslash before a new line is nothing; single quotes
take everything up to the next one as it is; double quotes take everything up to the next one that is not escaped,
a backslash in them escaping only `$`, `` ` ``, `"`, `\` and a new line, as `sh` reads them. `''` and `""` make an
empty word. Nothing is expanded — `$NAME`, `~`, `*` stay as they are — and `;`, `|`, `&` and `#` are characters of a
word. Python's `shlex.split` gives the same words but for a backslash before a new line and before `$` or `` ` `` in
double quotes, where it keeps the backslash and `sh` does not.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the command line |

## Return value

The words, or the [error](error/README.md) [errc::invalid_argument](errc.md) for a quote left open (the error's path
`no closing quotation`) or a backslash at the end (`no escaped character`), the error's count the offset of the quote
or the backslash. The operation is `shell_split`.

## Complexity

Linear in the size of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> args = io::shell_split("grep -e 'two words' \"say \\\"hi\\\"\" a\\ b $HOME").value();
    for (const string& a : args) {
        println("[{}]", a);
    }
    auto open = io::shell_split("echo 'unfinished");
    println("{} at {}", open.error().message(), open.error().count());
}
```

Output:

```text
[grep]
[-e]
[two words]
[say "hi"]
[a b]
[$HOME]
shell_split no closing quotation: invalid command line at 5
```

## See also

- [shell_quote](shell_quote.md): the other direction
- [command](command/README.md): the words run as a program
