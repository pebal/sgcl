[sgcl](../README.md) › [encoding](README.md) › [compound_file](compound_file/README.md)

# sgcl::encoding::compound_file::entry

```cpp
#include <sgcl/encoding/compound_file.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class compound_file {
    public:
        struct entry {
            string path;
            bool storage = false;
            uint64_t size = 0;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::compound_file::entry` is a storage or a stream of a [compound_file](compound_file/README.md), as
[entries](compound_file/entries.md) lists them and [find](compound_file/find.md) gives one: its path, whether it is a
storage, a stream's size. A plain struct, copied out of the file's directory.

## Member objects

| Object | Description |
|---|---|
| `path` | the names of its storages and its own joined by `/`, as the file spells them (UTF-8): `"\x06DataSpaces/Version"` |
| `storage` | `true` for a storage, `false` for a stream |
| `size` | a stream's bytes; 0 for a storage |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Images/Fotografía", vector<byte>(1234));
    auto file = encoding::compound_file::read(w.to_bytes().value()).value();
    for (const auto& [path, storage, size] : file.entries()) {
        println("{} {} {}", path, storage, size);
    }
}
```

Output:

```text
Images true 0
Images/Fotografía false 1234
```

## See also

- [compound_file::entries](compound_file/entries.md), [compound_file::find](compound_file/find.md)
- [sgcl::encoding::compound_file](compound_file/README.md)
