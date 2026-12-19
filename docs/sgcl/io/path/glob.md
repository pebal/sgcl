[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::glob

```cpp
expected<vector<string>, error> glob(string_view pattern) noexcept;
```

Returns the paths of the file system that match the pattern, Go's `filepath.Glob`, with the rules of
[match](match.md): without `**`, braces or hidden names, which [io::glob](../glob.md) has as the shell and Python's
glob have them. The directory part may hold patterns of its own (`src/*/*.cpp`): each directory that matches is
read in turn. The paths are sorted within each directory, and are relative when the pattern is. A directory that
cannot be read is skipped, as Go skips it, and one whose listing fails part way keeps the matches read before the
failure; a pattern without a meta character (`*`, `?`, `[`, `\`) names the file, which is the result when it exists
as a name, a symbolic link whose target is gone among them (Go's `Lstat`); an empty pattern names none.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern of the paths |

## Return value

The matching paths, empty when there are none, or an [error](../error/README.md) with `errc::invalid_pattern` for a
malformed pattern (a `[` never closed, a `\` at the end, a range whose end is below its start, more than 64 `?` and
classes in a part of an element between two `*`), the error's operation `glob` and its path the pattern; or `ENAMETOOLONG`, its operation `glob`
and its path the directory or the name, for a path the walk reaches that is longer than the system takes
(`PATH_MAX`) and is there, never skipped as an unreadable directory is; one with an element that is not there names
nothing.

## Complexity

Linear in the number of entries of the directories read, and the sort of the matches of each.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("src/net");
    io::mkdir_all("src/core");
    for (const char* name : {"src/main.cpp", "src/net/socket.cpp", "src/net/socket.h",
                             "src/core/vector.cpp"}) {
        io::write_file(name, string());
    }
    println("{}", io::path::glob("src/*/*.cpp").value());
    println("{}", io::path::glob("src/*.cpp").value());
    println("{}", io::path::glob("src/net/socket.h").value());
    println("{}", io::path::glob("docs/*.md").value());
    println("{}", io::path::glob("src/[").error().message());
}
```

Output:

```text
["src/core/vector.cpp", "src/net/socket.cpp"]
["src/main.cpp"]
["src/net/socket.h"]
[]
glob src/[: invalid pattern
```

## See also

- [match](match.md): the rules of a pattern
- [io::glob](../glob.md): `**`, braces and hidden names, as Python's glob
- [read_dir](../read_dir.md), [walk_dir](../walk_dir.md): the entries of a directory, and of a tree
- [sgcl::io::path](README.md)
