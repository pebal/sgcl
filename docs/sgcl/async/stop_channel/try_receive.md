[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::try_receive

```cpp
bool try_receive() const noexcept;
```

Receives a signal if one is there, without waiting. Nothing is ever sent on a stop's channel, so it gives `false`
before the stop and after it; [closed](closed.md) is the look that tells the two apart.

## Parameters

None.

## Return value

`false`.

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
    println("{}", stop.try_receive());
    source.request_stop();
    println("{}", stop.try_receive());
}
```

Output:

```text
false
false
```

## See also

- [closed](closed.md): whether the stop has come
- [sgcl::async::stop_channel](README.md)
