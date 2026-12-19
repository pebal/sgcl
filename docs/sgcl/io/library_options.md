[sgcl](../README.md) › [io](README.md)

# sgcl::io::library_options

```cpp
#include <sgcl/io/library.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct library_options {
        bool global = false;
        bool lazy = false;
        bool path_only = false;
    };
}
```

`sgcl::io::library_options` is how [open_library](open_library.md) loads a library beyond the one-line form.

## Member objects

| Field | Description |
|---|---|
| `global` | its symbols for the libraries loaded after it (`RTLD_GLOBAL`); `false`: its own (`RTLD_LOCAL`) |
| `lazy` | a function bound at its first call (`RTLD_LAZY`); `false`: every one at the load (`RTLD_NOW`), a missing one an error then |
| `path_only` | a bare name (no `/`) refused with `invalid_argument` before the loader sees it, for a program that names its libraries by path: on macOS the loader looks for a bare name in the working directory too; `false`: a bare name looked for by the loader |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto z = io::open_library(io::library_file_name("z"), {.lazy = true});
    println("{}", z.has_value());
}
```

Output:

```text
true
```

A program that names its libraries by path, a bare name refused before the loader looks for it:

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto bare = io::open_library("libz.dylib", {.path_only = true});
    println("{}", bare.error().message());
}
```

Output:

```text
open_library libz.dylib: Invalid argument
```

## See also

- [open_library](open_library.md)
