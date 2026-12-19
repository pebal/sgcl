[sgcl](../README.md) › [io](README.md)

# sgcl::io::shell_quote

```cpp
#include <sgcl/io/shell.h>   // or <sgcl/io.h>

namespace sgcl::io {
    string shell_quote(string_view arg) noexcept;               // (1)
    string shell_quote(const vector<string>& args) noexcept;    // (2)
}
```

Quotes for a POSIX shell, so that `sh` reads the text back as the arguments it was made of: what a command run
through SSH needs, whose text the remote user's shell splits, and a command line written into a script. Python's
`shlex.quote` and `shlex.join`, byte for byte.

1. One argument: as it is when it is not empty and holds only ASCII letters, digits and `@%+=:,./-_`; otherwise in
   single quotes, inside which `sh` takes every byte as it is, a single quote of the argument written `'"'"'` (the
   quotes closed, the quote in double quotes, the quotes opened again). An empty argument is `''`.
2. Every argument quoted as (1), spaces between them.

## Parameters

| Parameter | Description |
|---|---|
| `arg` | the argument |
| `args` | the arguments, in order |

## Return value

The text for the shell.

## Complexity

Linear in the bytes of the arguments.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::shell_quote("report.txt"));
    println("{}", io::shell_quote("my report.txt"));
    println("{}", io::shell_quote("it's"));
    println("{}", io::shell_quote(vector<string>{"grep", "-r", "$HOME", "a b", ""}));
}
```

Output:

```text
report.txt
'my report.txt'
'it'"'"'s'
grep -r '$HOME' 'a b' ''
```

## See also

- [shell_split](shell_split.md): the other direction
- [command](command/README.md): a program run with its arguments as a list, no shell between
