[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::capacity

```cpp
size_type capacity() const noexcept;
```

Returns the number of signals the channel's buffer holds: a stop's channel is a rendezvous, with no buffer.

## Parameters

None.

## Return value

`0`.

## Complexity

Constant.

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
    println("{}", stop.capacity());
}
```

Output:

```text
0
```

## See also

- [closed](closed.md): whether the stop has come
- [sgcl::async::stop_channel](README.md)
