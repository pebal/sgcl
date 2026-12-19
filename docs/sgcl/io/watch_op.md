[sgcl](../README.md) › [io](README.md)

# sgcl::io::watch_op

```cpp
#include <sgcl/io/watch.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class watch_op : uint8_t {
        created = 1,
        modified = 2,
        removed = 4,
        renamed = 8,
        attribute = 16,
        overflow = 32,
    };

    constexpr watch_op operator|(watch_op a, watch_op b) noexcept;
    constexpr bool operator&(watch_op a, watch_op b) noexcept;
}
```

`sgcl::io::watch_op` is what happened to a path, in a [watch_event](watch_event.md) of [watch](watch.md): flags, or-ed
when the system merged several operations of a path into one event, or when the rescan after lost events found an
entry of another type at a path (`removed | created`), tested with `&`.

| Value | Description |
|---|---|
| `created` | the path was made: a file, a directory, a link; from the rescan after lost events, also a path the watch told of since its last listing without ever telling it made (its creation's event lost), so it may come after a `modified` of it |
| `modified` | its contents were written; from the rescan after lost events, also a file the watch told of since its last listing and knows made (found by a listing, or told `created`), so such a path may come a second time |
| `removed` | it was removed |
| `renamed` | it was renamed, either name: a stat tells the new name from the old |
| `attribute` | its permissions, owner, times or extended attributes changed |
| `overflow` | events were lost, the system's queue or the records waiting full. With the watched path as its path: the watch listed again what it watches and sent what changed before this event. With an empty path: it could not tell, and the program reads again what matters ([watch](watch.md)) |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::watch_op ops = io::watch_op::created | io::watch_op::modified;
    println("{} {}", ops & io::watch_op::modified, ops & io::watch_op::removed);
}
```

Output:

```text
true false
```

## See also

- [watch_event](watch_event.md), [watch](watch.md)
