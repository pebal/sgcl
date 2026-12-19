[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md) › [lease](README.md)

# sgcl::async::pool\<T\>::lease::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the lease holds a resource: false for a lease moved from or [discarded](discard.md).

## Parameters

None.

## Return value

`true` when the lease holds a resource.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> p([] { return 1; });
    auto l = p.get().wait();
    println("{}", (bool)*l);
    l->discard();
    println("{}", (bool)*l);
}
```

Output:

```text
true
false
```

## See also

- [discard](discard.md): the resource dropped
- [sgcl::async::pool\<T\>::lease](README.md)
