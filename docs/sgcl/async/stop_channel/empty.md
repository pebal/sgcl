[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::empty

```cpp
bool empty() const noexcept;
```

Checks whether no signal is in the channel's buffer and no sender waits: always, since nothing is ever sent on a stop's channel.

## Parameters

None.

## Return value

`true`.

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
    println("{}", stop.empty());
}
```

Output:

```text
true
```

## See also

- [closed](closed.md): whether the stop has come
- [sgcl::async::stop_channel](README.md)
