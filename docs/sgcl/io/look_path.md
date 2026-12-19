[sgcl](../README.md) › [io](README.md)

# sgcl::io::look_path

```cpp
#include <sgcl/io/exec.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> look_path(const string& file) noexcept;
}
```

Returns the executable a name stands for, Go's `exec.LookPath`: the name itself when it holds a `/` and names an
executable regular file, else the first executable regular file of that name in the directories of `PATH`, in
their order. [command::start](command/start.md) looks its program up so.

A name without a `/` never comes from the current directory, which may be one anybody writes to (a cloned
repository, a download, `/tmp`): a file found through an entry of `PATH` that is not an absolute directory (an empty
entry, `.`, `bin`) is `errc::not_found`, as Go's `exec.ErrDot` refuses it, and so is every name when `PATH` is unset
or empty, which has no entry at all. A program in the current directory is run by a path, `./tool`.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the name of the program, or a path to it |

## Return value

The path of the executable, or the [error](error/README.md) `errc::not_found` (`executable file not found in PATH`) when
there is none: the name empty, `PATH` unset or empty, or the first file found under an entry that is not absolute;
[errc::invalid_path](errc.md) for a name with a NUL byte inside, which the system would end there. The operation is
`look_path` and the path the name.

## Complexity

Linear in the number of directories of `PATH`: a `stat` and an `access` in each until one has the file.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::look_path("/bin/sh").value_or("?"));
    if (auto found = io::look_path("no-such-program"); !found) {
        println("{}", found.error().message());
    }
    if (auto sh = io::look_path("sh")) {
        println("{}", io::path::base(*sh));
    }
}
```

Output:

```text
/bin/sh
look_path no-such-program: executable file not found in PATH
sh
```

## See also

- [command](command/README.md): the program started under the path found
- [executable](executable.md): the path of the running program
