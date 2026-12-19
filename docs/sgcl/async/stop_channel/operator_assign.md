[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::operator=

```cpp
stop_channel& operator=(const stop_channel& other) noexcept;    // (1)
stop_channel& operator=(stop_channel&& other) noexcept;         // (2)
```

Makes the handle one of the stop's channel `other` is of; the state the handle named before is the collector's
once nothing else holds it. A wait in progress through the old handle is not affected: it holds its own state.

1. Copies the handle.
2. Moves the handle; `other` stands for the same channel still.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle assigned from |

## Return value

`*this`.

## Complexity

Constant: one tracked word copied.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::stop_source first;
    async::stop_source second;
    async::stop_channel stop = first.token().channel();
    stop = second.token().channel();
    second.request_stop();
    println("{} {}", stop.closed(), first.token().channel().closed());
}
```

Output:

```text
true false
```

## See also

- [(constructor)](stop_channel.md): another handle of the same channel
- [sgcl::async::stop_channel](README.md)
