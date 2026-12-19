[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::find

```cpp
optional<entry> find(string_view path) const;                              // (1)
optional<entry> find(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

The [entry](../compound_file-entry.md) of a path, a storage or a stream: the names of its storages and its own
joined by `/`, compared without case as the format compares them (each UTF-16 unit by Unicode's simple uppercase
mapping). `nullopt` when there is none, for a path that is not UTF-8, and on a default-constructed compound file.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path, `"Info/Title"` |

## Return value

A copy of the entry, or `nullopt`.

## Complexity

Logarithmic in the entries, each comparison linear in the path.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("\x05SummaryInformation", vector<byte>(200));
    w.add_storage("Macros");
    auto file = encoding::compound_file::read(w.to_bytes().value()).value();

    auto info = file.find("\x05summaryinformation");
    println("{} {}", info->path.size(), info->size);
    println(file.find("MACROS")->storage);
    println(file.find("Macros/Module1").has_value());
}
```

Output:

```text
19 200
true
false
```

## See also

- [entries](entries.md): every entry
- [stream](stream.md), [open_stream](open_stream.md): a stream's bytes
- [sgcl::encoding::compound_file](README.md)
