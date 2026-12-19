[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::entries

```cpp
slice<const entry> entries() const noexcept;
```

Every storage and stream of the file but the root, each with its path ([entry](../compound_file-entry.md)), in the
format's order of paths ([MS-CFB] 2.6.4): a storage before what it holds, and the names of one storage by their
length in UTF-16 units first, then by their units in uppercase. A default-constructed compound file has none.

## Parameters

None.

## Return value

The entries, a [slice](../../core/slice/README.md) of the buffer they lie in, nothing copied: they live as long as any
slice of them, after the compound file and every copy of it are gone.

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
    w.add_stream("Summary", vector<byte>(8));
    w.add_stream("Data/Big", vector<byte>(8));
    w.add_stream("Doc", vector<byte>(8));
    w.add_stream("Ab", vector<byte>(8));
    auto file = encoding::compound_file::read(w.to_bytes().value()).value();
    for (const auto& e : file.entries()) {
        println(e.path);
    }
}
```

Output:

```text
Ab
Doc
Data
Data/Big
Summary
```

## See also

- [find](find.md): one entry by its path
- [sgcl::encoding::compound_file](README.md)
