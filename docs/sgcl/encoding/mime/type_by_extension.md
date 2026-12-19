[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::type_by_extension, extensions_by_type

```cpp
static string type_by_extension(string_view name) noexcept;             // (1)
static vector<string> extensions_by_type(string_view type) noexcept;    // (2)
```

1. The type of a file by its name or by its extension: `".html"`, `"photo.JPG"`, `"a/b.tar.gz"`; the extension
   is what follows the last `.` of the last component, looked up in any case.
2. The extensions of a type, its parameters and its case ignored, each with its dot, sorted.

The table is built in: Go's built-in types as Go writes them (text types with `; charset=utf-8`) and the common types
of the web by IANA's names, the same on every machine. Go also reads the machine's `mime.types`, so its answer may
differ there (`.xml`, `text/xml; charset=utf-8` here, is `application/xml` under macOS's Apache table).

## Parameters

| Parameter | Description |
|---|---|
| `name` | a file's name or path, or an extension with its dot |
| `type` | a media type, with or without its parameters |

## Return value

1. The type, or an empty string when the name has no extension or the table does not know it.
2. The extensions, empty when the table has none of the type.

## Complexity

1. Logarithmic in the size of the table.
2. Linear in the size of the table.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* name : {"index.html", "photos/IMG_0001.JPG", "archive.tar.gz", "Makefile"}) {
        println("{}: [{}]", name, encoding::mime::type_by_extension(name));
    }
    for (const auto& ext : encoding::mime::extensions_by_type("image/jpeg")) {
        println(ext);
    }
}
```

Output:

```text
index.html: [text/html; charset=utf-8]
photos/IMG_0001.JPG: [image/jpeg]
archive.tar.gz: [application/gzip]
Makefile: []
.jpeg
.jpg
```

## See also

- [sniff](sniff.md)
- [sgcl::encoding::mime](README.md)
