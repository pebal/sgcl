[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::stem

```cpp
string_slice stem(const string& path) noexcept;          // (1)
string_slice stem(const string_slice& path) noexcept;    // (2)
```

Returns the last element of `path` without its extension: [base](base.md) up to its last dot, what is left when
[ext](ext.md) is taken away. Go has no such function; `std::filesystem::path::stem` is the same but for a name that
begins with its only dot, which is all extension here as in Go's `Ext` (`.bashrc` has the stem `""`).

The stem is a piece of the path, so it is returned as a [string_slice](../../core/slice/README.md) of the
argument's owner, where it lies, with no copy: it stays valid when the argument is gone. An empty result holds no
owner.

1. A [string](../../core/string/README.md). A literal, a `char*` or a `const char*` and a `std::string` reach this
   form through a string made at the call, which the result holds; so does a text built per call, a document's node
   or a type with `as_string()` alone. A `string_view` reaches it as the copy the call spells,
   `io::path::stem(string(view))`.
2. A piece of a string, a `string_slice`; the result holds the slice's owner.

A text-family object with an `as_slice()` of its own converts to both forms, so its call spells
`io::path::stem(x.as_slice())`. The cost is [ext](ext.md)'s: no allocation for a string or a slice, the one string
made at the call for another text.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path |

## Return value

The last element up to its last dot, a piece of the argument; the whole last element when it has no dot; an empty
slice when nothing is left.

## Complexity

Linear in the length of `path`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* p : {"/a/b/c.tar.gz", "notes.txt", ".bashrc", "Makefile"}) {
        println("\"{}\" -> \"{}\"", p, io::path::stem(p));
    }
}
```

Output:

```text
"/a/b/c.tar.gz" -> "c.tar"
"notes.txt" -> "notes"
".bashrc" -> ""
"Makefile" -> "Makefile"
```

Every `*.jpeg` under a directory renamed to `*.jpg`:

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("photos/2024");
    for (const char* name : {"photos/a.jpeg", "photos/b.png", "photos/2024/c.jpeg"}) {
        io::write_file(name, string("..."));
    }
    io::walk_dir("photos", [](const io::directory_entry& e, const optional<io::error>&) {
        if (io::path::ext(e.path) == ".jpeg") {
            auto name = io::path::stem(e.path) + ".jpg";
            auto to = io::path::join(io::path::dir(e.path), name);
            if (auto renamed = io::rename(e.path, to)) {
                println("{} -> {}", e.path, io::path::base(to));
            } else {
                eprintln(renamed.error().message());
            }
        }
        return io::walk_action::next;
    });
}
```

Output:

```text
photos/2024/c.jpeg -> c.jpg
photos/a.jpeg -> a.jpg
```

## See also

- [ext](ext.md): the extension
- [base](base.md): the last element
- [walk_dir](../walk_dir.md), [rename](../rename.md): the walk and the rename of the second program
- [sgcl::io::path](README.md)
