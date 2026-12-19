[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_reader](README.md)

# sgcl::net::http::event_reader::retry

```cpp
optional<duration> retry() const;
```

The last reconnection time the stream set (a `retry` field: milliseconds, ASCII digits alone) as of the events
[next](next.md) gave. A `retry` in an event's block counts with that event; one in a block without data, and one in a
block the end cut, at its place in the stream (`retry: 7000`, an empty line, `data: a`: 7000 after `a`, none before).
Once next gave the end, the last one read. None when the stream set none.

## Parameters

None.

## Return value

The reconnection time, or none.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::event_reader events(io::reader(make_tracked<io::buffer>("data: a\n\nretry: 1500\ndata: b\n\n")));
    events.next();
    println("{}", events.retry() ? events.retry()->to_string() : string("none"));
    events.next();
    println("{}", events.retry()->to_string());
}
```

Output:

```text
none
1.5s
```

## See also

- [event_source](../event_source/README.md): what heeds it
- [sgcl::net::http::event_reader](README.md)
