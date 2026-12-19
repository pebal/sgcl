[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::stop_channel)

```cpp
bool operator==(const stop_channel& a, const stop_channel& b) noexcept;
```

Checks whether two handles are of the same stop's channel: they are when they were made from tokens of the same
source, or copied from one another. `!=` is the negation, by the rewriting rules of C++20.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles compared |

## Return value

`true` when both are of the same stop's channel.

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
    async::stop_source other;
    async::stop_channel stop = source.token().channel();
    println("{} {}", stop == source.token().channel(), stop != other.token().channel());
}
```

Output:

```text
true true
```

## See also

- [sgcl::async::stop_channel](README.md)
