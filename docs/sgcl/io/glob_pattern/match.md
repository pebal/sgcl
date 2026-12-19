[sgcl](../../README.md) › [io](../README.md) › [glob_pattern](README.md)

# sgcl::io::glob_pattern::match

```cpp
bool match(string_view path) const noexcept;
```

Checks whether `path` matches the pattern: its components, separated by `/`, against the pattern's — a wildcard
component against one, `**` against any number of them, none hidden unless the
[options](../glob_options.md) say so. A path that begins with `/` matches a pattern that does, and only one. A path
ending in `/` is a directory: it is matched only by a pattern ending in `/` (which asks for one) or in `**` (`a/` by
`a/**`, the directory itself, as [glob](../glob.md) writes it). The path is taken as written, not cleaned: an empty
component (`a//b`) is skipped, `.` and `..` match only themselves. What [glob](../glob.md) tests each path with, and
what Python's `glob.translate` says, case for case.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path, its separators `/` |

## Return value

`true` when the path matches. A path longer than 64 KiB is not a path — far above `PATH_MAX` on every system — and
matches nothing: `false`, decided before anything of it is read.

## Complexity

For each alternative of its braces, linear in the path's length times the components with a wildcard of the
alternative's runs between two `**` (each such component tested at a component of the path at most once a place, in
time linear in that component of the path, whatever the length of a class: the components with a wildcard are
compiled once, their classes into sets). Across the alternatives the work adds up: with the path at most 64 KiB and
the limits of the pattern (1024 alternatives, 64 components with a wildcard in a run between two `**` and 4096 in all
the alternatives), the worst pattern measured against the longest path takes about 2·10^10 instructions (0.9 s on an
Apple M-series core): 64 alternatives each searching 32 767 components for a run of 64 wildcard components that all
match but the last. 1024 alternatives each with a class of 16 KB as its run take 3.4·10^9 (0.15 s), each scanning
the path for a run of one literal component 2.2·10^9 (0.1 s). With `**`, the components
before the first one and after the last one are matched at the path's two ends, and each run of components between
two `**` where it first fits after the run before it, so a run is tried at most once at each component of the path.
A run whose tries compare more than a few of its components a place on average is searched from there on by its runs
of components without wildcards, each looked for in the path's bytes by a linear search, and its components with a
wildcard (64 at most) tested only where those agree: linear in the path's bytes and the run's, times those components.
The path is split into its components once for all the alternatives, its hidden ones found then, so an alternative
reads only what its own parts need. Nothing is allocated for a pattern without `**`; with it, the path's components
(8 bytes each) and the places of its hidden ones (4 bytes each), and for a run searched so its own bytes and 4 bytes
for each of them, while it is searched.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::glob_pattern tests("**/*_test.{cpp,go}");
    for (const char* path : {"net/http/client_test.cpp", "client_test.go", "net/client.cpp", ".git/x_test.go"}) {
        println("{} {}", path, tests.match(path));
    }
    io::glob_pattern dirs("build/**/");
    println("{} {}", dirs.match("build/debug/"), dirs.match("build/debug"));
}
```

Output:

```text
net/http/client_test.cpp true
client_test.go true
net/client.cpp false
.git/x_test.go false
true false
```

## See also

- [glob](../glob.md): the paths of the file system that match
- [path::match](../path/match.md): Go's matching, component by component
- [sgcl::io::glob_pattern](README.md)
