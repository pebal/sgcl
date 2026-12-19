[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::stop_channel

```cpp
stop_channel(const stop_channel& other) noexcept;    // (1)
stop_channel(stop_channel&& other) noexcept;         // (2)
```

Makes another handle of the stop's channel `other` is of: the same state, kept alive by both. A handle is made by
[stop_token::channel](../stop_token/channel.md); there is no other constructor.

1. Copies the handle.
2. Moves the handle: its word copied, as a move of every handle of the module copies it, so `other` stands for
   the same channel still ([README: Handles](../README.md#handles)).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the handle copied or moved from |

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
    async::stop_source source;
    async::stop_channel stop = source.token().channel();
    async::stop_channel copy = stop;
    println("{}", copy == stop);
}
```

Output:

```text
true
```

## See also

- [operator=](operator_assign.md): makes a handle one of another stop's channel
- [sgcl::async::stop_channel](README.md)
