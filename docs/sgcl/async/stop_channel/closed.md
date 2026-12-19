[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::closed

```cpp
bool closed() const noexcept;
```

Checks whether the channel is closed, that is whether the stop has been requested: the same answer as
[stop_token::stop_requested](../stop_token/stop_requested.md).

## Parameters

None.

## Return value

`true` once the stop has been requested, `false` before.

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
    println("{}", stop.closed());
    source.request_stop();
    println("{}", stop.closed());
}
```

Output:

```text
false
true
```

## See also

- [receive](receive.md): the wait for the close
- [sgcl::async::stop_channel](README.md)
