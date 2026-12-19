[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [writer](README.md)

# sgcl::encoding::xml::writer::value

```cpp
template<class T> const writer& value(string_view name, const T& v) const;              // (1)
template<class V, class T>
const writer& value(string_view name, const V& v, const mapper_view<T>& view) const;    // (2)
```

Writes a value of a program's type as the element `name`, mapped as
[A program's types](../xml/README.md#a-programs-types) says: [xml::from](../xml/from.md), then [node](node.md). Go's
`Encoder.Encode(v)` and `EncodeElement(v, start)`. A value with no form in XML (a map, a variant…) is a mistake
(`errc::unsupported_value`, with its path), kept as the others are and given by [flush](flush.md). A stream of
values is written a value at a time, in the memory of one.

1. By the default views of the types.
2. Every `T` the value reaches through `view` ([mapper_view](../../core/mapper_view/README.md)), as
   [xml::from](../xml/from.md)`(name, v, view)` makes it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the element |
| `v` | the value |
| `view` | (2) the view the `T`s are written through |

## Return value

`*this`.

## Complexity

Linear in the size of the value.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); what the `describe` of `T` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct reading {
    string sensor;
    double celsius = 0;

    void describe(field_list& f) {
        f.add("sensor", sensor).attribute();
        f.add("celsius", celsius).text();
    }
};

int main() {
    encoding::xml::writer w(io::stdout, encoding::xml::pretty);
    w.start("log");
    for (int i : range(3)) {
        w.value("reading", reading{"t" + to_string(i), 20.5 + i});
    }
    w.end();
    w.flush().value();
    println();
}
```

Output:

```text
<log>
  <reading sensor="t0">20.5</reading>
  <reading sensor="t1">21.5</reading>
  <reading sensor="t2">22.5</reading>
</log>
```

## See also

- [node](node.md): a node of a tree, whole
- [reader::read](../xml-reader/read.md): `read<T>`, the way back
- [xml::stringify](../xml/stringify.md): the text of a value without a stream
- [sgcl::encoding::xml::writer](README.md)
