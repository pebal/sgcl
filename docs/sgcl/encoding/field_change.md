[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::field_change

```cpp
#include <sgcl/encoding/graph.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct field_change {
        string path;
        string before;
        string after;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::field_change` is a change [diff_fields](diff_fields.md) found: where, and the value before and after
as [debug_string](debug_string.md) writes them, `(none)` for a value that is not there.

## Member objects

| Object | Description |
|---|---|
| `path` | the JSON Pointer of the change (RFC 6901): the fields' names, the elements' indexes, the keys, `~` as `~0` and `/` as `~1`; empty for the value itself; or, of a long path past the bound below, where it begins and what follows |
| `before` | the value before, or `(none)` |
| `after` | the value after, or `(none)` |

The paths longer than 256 characters of one result are whole while they come to at most 1 MiB. One past that begins at an
earlier change of the same result, the one before it, `#(change 12, 2 up)#/next/v`: the path of change 12, counted from
0, without its last two steps, then `/next/v`; `#(change 12)#/v` goes on from the whole of that path. It does where that
is shorter: a path that shares with the one before it no more characters than such a beginning has is whole, however
many there are. Change 12's own path may begin so too, so a program that needs them whole puts them together in the
result's order. Such a text is no JSON Pointer, which is empty or begins with `/`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct bin {
    vector<int> sizes;

    void describe(field_list& f) {
        f.add("sizes", sizes);
    }
};

int main() {
    for (const auto& [path, before, after] : encoding::diff_fields(bin{{1, 2}}, bin{{1, 3, 4}})) {
        println("{} {} {}", path, before, after);
    }
}
```

Output:

```text
/sizes/1 2 3
/sizes/2 (none) 4
```

## See also

- [diff_fields](diff_fields.md)
- [sgcl::encoding](README.md)
