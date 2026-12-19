[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::json::writer::operator=

```cpp
writer& operator=(const writer& other) noexcept;    // (1), implicitly declared
writer& operator=(writer&& other) noexcept;         // (2), implicitly declared
```

Makes this handle one of the writer `other` holds — one text gathered, one stream, one mistake, shared — or an empty
one when `other` is empty.

1. `other` keeps the writer: the two handles share it.
2. The same; `other` stays the same writer, a move of the word being a copy.

The writer this handle held before is not flushed by the assignment; other handles may still write into it and flush
it, and a writer no handle holds is left to the collector with what it gathered and did not flush.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle whose writer this one takes |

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
    io::buffer out;
    encoding::json::writer w;
    w = encoding::json::writer(out);
    encoding::json::writer same = w;
    w.begin_array().value(1);
    same.value(2).end_array();
    w.flush().value();
    print(out.text());
}
```

Output:

```text
[1,2]
```

## See also

- [(constructor)](json-writer.md): a copy that shares the writer
- [operator==](operator_cmp.md): whether two handles are one writer
- [sgcl::encoding::json::writer](README.md)
