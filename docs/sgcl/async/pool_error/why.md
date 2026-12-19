[sgcl](../../README.md) › [async](../README.md) › [pool_error](README.md)

# sgcl::async::pool_error::why

```cpp
reason why() const noexcept;
```

The reason of the error: `closed`, `timed_out` or `failed`.

## Parameters

None.

## Return value

The reason.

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
    async::pool_error e(async::pool_error::reason::timed_out);
    println("{}", e.why() == async::pool_error::reason::timed_out);
}
```

Output:

```text
true
```

## See also

- [message](message.md): its text
- [sgcl::async::pool_error](README.md)
