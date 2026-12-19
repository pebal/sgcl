[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [client](README.md)

# sgcl::net::nats::client::close

```cpp
expected<void, io::error> close() const;
```

The connection closed at once; the subscriptions end, what they received staying to be read. Publications still
buffered are dropped: [flush](flush.md) or [drain](drain.md) first to have them sent.

## Parameters

None.

## Return value

Nothing, or the close's error.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- `std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be
  started ([async: The rules](../../../async/README.md#the-rules), 5): it comes after the connection is closed, every
  subscription ended and every request and flush waiting woken, each woken task queued for the workers' next start,
  and in place of the result.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    if (auto done = nc.close(); !done) println("{}", done.error().message());
    println("{}", bool(nc.publish("x", "y")));
}
```

Output:

```text
false
```

## See also

- [drain](drain.md)
- [client](README.md)
