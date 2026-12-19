[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::compound_file_limits

```cpp
#include <sgcl/encoding/compound_file.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct compound_file_limits {
        uint64_t max_stream = uint64_t(256) << 20;
        size_t max_entries = 100000;
    };

    class compound_file {
    public:
        using limits = compound_file_limits;
    };
}
```

`sgcl::encoding::compound_file_limits`, `compound_file::limits` by its other name, is what a reading of a
[compound_file](compound_file/README.md) accepts before it refuses: the storages and streams of its directory, and the
bytes [stream](compound_file/stream.md) gives whole. A plain struct, its fields set by name and passed to
[read](compound_file/read.md), [open](compound_file/open.md) or [load](compound_file/load.md); the compound file keeps
it for its later reads.

What the limits do not hold is bounded by the file itself: a size, a count or a chain the file declares is believed
only as far as the file's bytes hold it, and the paths' text together by four times the directory's bytes.

## Member objects

| Object | Description |
|---|---|
| `max_stream` | the bytes of a stream [stream](compound_file/stream.md) reads whole; past it `errc::limit_exceeded`, nothing allocated; [open_stream](compound_file/open_stream.md) is not held by it; 256 MiB |
| `max_entries` | the storages and streams of the directory, the root not counted; past it opening is `errc::limit_exceeded`; 100 000 |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    for (int i : range(20)) {
        w.add_stream(txt::format("Part{}", i), vector<byte>(10));
    }
    vector<byte> bytes = w.to_bytes().value();
    println(encoding::compound_file::read(bytes, {.max_entries = 10}).error().message());
    println(encoding::compound_file::read(bytes)->entries().size());
}
```

Output:

```text
offset 0: compound file: more storages and streams than limits::max_entries
20
```

## See also

- [compound_file](compound_file/README.md)
- [sgcl::encoding](README.md)
