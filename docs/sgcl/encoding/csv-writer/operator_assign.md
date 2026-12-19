[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [writer](README.md)

# sgcl::encoding::csv::writer::operator=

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
    encoding::csv::writer w;
    w = encoding::csv::writer(out);
    encoding::csv::writer same = w;
    w.write({"name", "port"});
    same.write({"web", "80"});
    w.flush().value();
    print(out.text());
}
```

Output:

```text
name,port
web,80
```

## See also

- [(constructor)](csv-writer.md): a copy that shares the writer
- [operator==](operator_cmp.md): whether two handles are one writer
- [sgcl::encoding::csv::writer](README.md)
