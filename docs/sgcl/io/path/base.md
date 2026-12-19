[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::base

```cpp
string_slice base(const string& path) noexcept;          // (1)
string_slice base(const string_slice& path) noexcept;    // (2)
```

Returns the last element of `path`, Go's `filepath.Base`: trailing separators are dropped first, then everything up
to the last separator. A path of separators alone gives `/`, and the empty path gives itself, where Go's gives `.`.
The text is taken as given, not [cleaned](clean.md).

The last element is a piece of the path, so it is returned as a [string_slice](../../core/slice/README.md) of the
argument's owner, where it lies, with no copy: it stays valid when the argument is gone. A name without a separator
is the whole argument; the `/` of a path of separators is its first byte; an empty result holds no owner.

1. A [string](../../core/string/README.md). A literal, a `char*` or a `const char*` and a `std::string` reach this
   form through a string made at the call, which the result holds; so does a text built per call, a document's node
   or a type with `as_string()` alone. A `string_view` reaches it as the copy the call spells,
   `io::path::base(string(view))`.
2. A piece of a string, a `string_slice`; the result holds the slice's owner.

A text-family object with an `as_slice()` of its own converts to both forms, so its call spells
`io::path::base(x.as_slice())`. The cost is [ext](ext.md)'s: no allocation for a string or a slice, the one string
made at the call for another text.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path |

## Return value

The last element, a piece of the argument; `/` for a path of separators alone; an empty slice for an empty path.

## Complexity

Linear in the length of `path`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* p : {"/a/b/c.tar.gz", "a/b/", "c", "/", ""}) {
        println("\"{}\" -> \"{}\"", p, io::path::base(p));
    }
}
```

Output:

```text
"/a/b/c.tar.gz" -> "c.tar.gz"
"a/b/" -> "b"
"c" -> "c"
"/" -> "/"
"" -> ""
```

## See also

- [dir](dir.md): everything but the last element
- [stem](stem.md), [ext](ext.md): the last element without its extension, and the extension
- [split](split.md): the directory and the file at once
- [sgcl::io::path](README.md)
