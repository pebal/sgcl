[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [reader](README.md)

# sgcl::encoding::json::reader::operator=

```cpp
reader& operator=(const reader& other) noexcept;    // (1), implicitly declared
reader& operator=(reader&& other) noexcept;         // (2), implicitly declared
```

Makes this handle one of the reader `other` holds — one position, one block, one error, shared — or an empty one
when `other` is empty.

1. `other` keeps the reader: the two handles share it.
2. The same; `other` stays the same reader, a move of the word being a copy.

The reader this handle held before is not read through it any more; other handles may still read it, and a reader no
handle holds is left to the collector, the rest of its input not read.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle whose reader this one takes |

## Return value

`*this`.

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
    encoding::json::reader r;
    for (string doc : {"[1]", "{\"a\": 2}"}) {
        r = encoding::json::reader(doc);
        println(r.read()->to_string());
    }
}
```

Output:

```text
[1]
{"a":2}
```

## See also

- [(constructor)](json-reader.md): a copy that shares the reader
- [operator==](operator_cmp.md): whether two handles are one reader
- [sgcl::encoding::json::reader](README.md)
