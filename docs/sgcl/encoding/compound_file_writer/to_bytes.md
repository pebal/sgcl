[sgcl](../../README.md) › [encoding](../README.md) › [compound_file_writer](README.md)

# sgcl::encoding::compound_file_writer::to_bytes

```cpp
expected<vector<byte>, error> to_bytes() const;
```

The file's bytes, laid out as [write](write.md) lays them out, in one vector of the file's size. The writer is not
changed.

## Parameters

None.

## Return value

The bytes, or the [error](../error/README.md) `errc::limit_exceeded` for a file of 2 GB or more (version 3's
bound), refused before anything is allocated.

## Complexity

Linear in the file's bytes, and n log n in its n entries.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Book", vector<byte>(5000));
    w.add_stream("Info/Title", vector<byte>(from_range, string("Quarterly report").as_span()));
    vector<byte> bytes = w.to_bytes().value();
    println("{} bytes, {} sectors of 512", bytes.size(), bytes.size() / 512);
    println(encoding::hex::encode(bytes.as_slice().subslice(0, 8)));
    println(bytes == w.to_bytes().value());
}
```

Output:

```text
7680 bytes, 15 sectors of 512
d0cf11e0a1b11ae1
true
```

## See also

- [write](write.md): the file into a stream
- [sgcl::encoding::compound_file_writer](README.md)
