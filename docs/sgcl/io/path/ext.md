[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::ext

```cpp
string_slice ext(const string& path) noexcept;          // (1)
string_slice ext(const string_slice& path) noexcept;    // (2)
```

Returns the extension of `path`, Go's `filepath.Ext`: the text from the last dot of the last element, the dot
included. A dot in a directory's name does not count, and a name that begins with its only dot is all extension
(`.bashrc`). The text is taken as given, not [cleaned](clean.md).

The extension is a piece of the path, so it is returned as a [string_slice](../../core/slice/README.md) of the
argument's owner, where it lies, with no copy: it stays valid when the argument is gone. An empty result holds no
owner.

1. A [string](../../core/string/README.md). A literal, a `char*` or a `const char*` and a `std::string` reach this
   form through a string made at the call, which the result holds; so does a text built per call, a document's node
   or a type with `as_string()` alone. A `string_view` reaches it as the copy the call spells,
   `io::path::ext(string(view))`.
2. A piece of a string, a `string_slice`; the result holds the slice's owner.

A text-family object with an `as_slice()` of its own converts to both forms, so its call spells
`io::path::ext(x.as_slice())`.

## How it works

The last element is searched from the end of the text, and the result is made once, from the argument's owner: a
string or a slice costs no allocation, a literal or another text the one string made at the call. A literal, a
`std::string` or a view's copy therefore costs more than a string or a slice the program already holds.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path |

## Return value

The extension with its dot, a piece of the argument; an empty slice when the last element has no dot.

## Complexity

Linear in the length of the last element. For (1) given a text other than a string, also linear in the whole text,
which the string made at the call copies.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* p : {"/a/b/c.tar.gz", "notes.txt", ".bashrc", "a.d/b", "Makefile"}) {
        println("\"{}\" -> \"{}\"", p, io::path::ext(p));
    }
}
```

Output:

```text
"/a/b/c.tar.gz" -> ".gz"
"notes.txt" -> ".txt"
".bashrc" -> ".bashrc"
"a.d/b" -> ""
"Makefile" -> ""
```

## See also

- [stem](stem.md): the last element without the extension
- [base](base.md): the last element
- [sgcl::io::path](README.md)
