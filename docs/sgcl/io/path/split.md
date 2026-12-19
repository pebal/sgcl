[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::split

```cpp
pair<string_slice, string_slice> split(const string& path) noexcept;          // (1)
pair<string_slice, string_slice> split(const string_slice& path) noexcept;    // (2)
```

Splits `path` after its last separator, Go's `filepath.Split`: the directory with its trailing separator as
written, and the file after it. Nothing is cleaned, so the two joined back as text are `path` again. A path without
a separator is a file alone, with an empty directory.

The two halves are pieces of the path, so they are returned as [string_slice](../../core/slice/README.md)s of the
argument's owner, where they lie, with no copy: they stay valid when the argument is gone. An empty half is an empty
slice, which holds no owner.

1. A [string](../../core/string/README.md); it calls (2) over the whole string, the same object. A literal, a `char*`
   or a `const char*` and a `std::string` reach this form through a string made at the call, which the halves hold;
   so does a text built per call, a document's node or a type with `as_string()` alone. A `string_view` reaches it as
   the copy the call spells, `io::path::split(string(view))`.
2. A piece of a string, a `string_slice`; the halves hold the slice's owner.

A text-family object with an `as_slice()` of its own converts to both forms, so its call spells
`io::path::split(x.as_slice())`. The cost is [base](base.md)'s: no allocation for a string or a slice, the one string
made at the call for another text.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path |

## Return value

A pair: the text up to the last separator, the separator included, and the text after it, both pieces of the
argument.

## Complexity

Linear in the length of `path`: one search for the last separator.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* p : {"/a/b/c.tar.gz", "a//b", "a/b/", "c"}) {
        auto [directory, file] = io::path::split(p);
        println("\"{}\" -> \"{}\" \"{}\"", p, directory, file);
    }
}
```

Output:

```text
"/a/b/c.tar.gz" -> "/a/b/" "c.tar.gz"
"a//b" -> "a//" "b"
"a/b/" -> "a/b/" ""
"c" -> "" "c"
```

## See also

- [dir](dir.md), [base](base.md): the two halves, the directory cleaned
- [split_list](split_list.md): a list of paths taken apart
- [sgcl::io::path](README.md)
