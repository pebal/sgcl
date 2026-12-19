[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_source](README.md)

# sgcl::net::http::operator==, operator!= (sgcl::net::http::event_source)

```cpp
friend bool operator==(const event_source& a, const event_source& b) noexcept;
```

Checks whether `a` and `b` are handles of the same source: copies of one handle, not two sources made apart, even of one URL. Two handles without a source are equal. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two hold the same source, or both none; `false` otherwise.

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
    net::http::event_source events("http://127.0.0.1:1/events");
    net::http::event_source copy = events;
    net::http::event_source other("http://127.0.0.1:1/events");
    println("{} {} {}", events == copy, events == other, events != other);
    println("{}", net::http::event_source() == net::http::event_source());
}
```

Output:

```text
true false true
true
```

## See also

- [(constructor)](event_source.md): a copy that is the same source
- [sgcl::net::http::event_source](README.md)
