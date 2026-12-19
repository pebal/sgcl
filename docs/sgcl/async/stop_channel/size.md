[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::size

```cpp
size_type size() const noexcept;
```

Returns the number of signals in the channel's buffer: a stop's channel has none.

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
    println("{}", stop.size());
}
```

Output:

```text
0
```

## See also

- [closed](closed.md): whether the stop has come
- [sgcl::async::stop_channel](README.md)
