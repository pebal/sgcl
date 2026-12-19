[sgcl](../README.md) › [core](README.md) › [collector](collector/README.md)

# sgcl::collector::heap_snapshot_options

```cpp
#include <sgcl/core/collector.h>   // or <sgcl/core.h>

namespace sgcl {
    class collector {
    public:
        struct heap_snapshot_options {
            bool strings = false;
        };
    };
}
```

`sgcl::collector::heap_snapshot_options` is what [write_heap_snapshot](collector/write_heap_snapshot.md) and
[heap_snapshot](collector/heap_snapshot.md) take beside their one-line forms: whether the snapshot carries the text of
the program's strings.

## Member objects

| Field | Description |
|---|---|
| `strings` | `false` (the default): every string's node is named `(string)` and no text of a string is in the snapshot; `true`: a string's node is named by its text, its first 1024 bytes, as V8 names its strings, so DevTools lists the values under `(string)`, and the snapshot holds what the strings hold, passwords and tokens among them |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string token = "secret-token-1234";
    string without = collector::heap_snapshot();
    string with = collector::heap_snapshot({.strings = true});
    println("{} {}", without.contains("secret-token-1234"), with.contains("secret-token-1234"));
}
```

Output:

```text
false true
```

## See also

- [write_heap_snapshot](collector/write_heap_snapshot.md), [heap_snapshot](collector/heap_snapshot.md): what take it
- [sgcl::collector](collector/README.md)
