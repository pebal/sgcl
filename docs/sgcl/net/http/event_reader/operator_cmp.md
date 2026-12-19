[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_reader](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::event_reader)

```cpp
friend bool operator==(const event_reader& a, const event_reader& b) noexcept;
```

Checks whether `a` and `b` are handles of the same reader: copies of one handle, not two readers made apart, even of one stream. Two handles without a stream are equal. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two hold the same reader, or both none; `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::reader body(make_tracked<io::buffer>("data: x\n\n"));
    net::http::event_reader events(body);
    net::http::event_reader copy = events;
    net::http::event_reader other(body);
    println("{} {} {}", events == copy, events == other, events != other);
    println("{}", net::http::event_reader() == net::http::event_reader());
}
```

Output:

```text
true false true
true
```

## See also

- [(constructor)](event_reader.md): a copy that is the same reader
- [sgcl::net::http::event_reader](README.md)
