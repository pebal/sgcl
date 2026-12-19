[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::json::writer::key

```cpp
const writer& key(string_view name) const;
```

The key of the next member of the object open, written with the escapes it needs, as a string is; the member's
value follows it. A key outside an object and a key after a key are mistakes, kept and reported by
[flush](flush.md). The writer does not look for a key written twice in one object: what it is given is what it
writes.

The key is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one,
a `std::string`, a literal, a `char*` or a `const char*` up to its NUL. It is written from where it lies, with no
string made of it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the key |

## Return value

`*this`, for the next step in the chain.

## Complexity

Linear in the length of `name`.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string unit = "a \"quoted\" unit";
    encoding::json::writer out(io::stdout);
    out.begin_object().key("width").value(3).key(unit).value("cm").end_object();
    out.flush();

    encoding::json::writer twice(io::stdout);
    twice.begin_object().key("a").key("b");
    println(twice.flush().error().message());
}
```

Output:

```text
{"width":3,"a \"quoted\" unit":"cm"}
json: two keys in a row: syntax error
```

## See also

- [value](value.md): the member's value
- [begin_object](begin_object.md): opens an object
- [sgcl::encoding::json::writer](README.md)
