[sgcl](../../README.md) › [encoding](../README.md) › [compound_file_writer](README.md)

# sgcl::encoding::compound_file_writer::compound_file_writer

```cpp
compound_file_writer();
```

An empty file: its root storage and nothing in it. Written as it is, it is a valid compound file of three sectors —
the header, the allocation table, the directory — 1536 bytes.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    vector<byte> bytes = w.to_bytes().value();
    println(bytes.size());
    println(encoding::compound_file::read(bytes)->entries().size());
}
```

Output:

```text
1536
0
```

## See also

- [add_storage](add_storage.md), [add_stream](add_stream.md)
- [sgcl::encoding::compound_file_writer](README.md)
