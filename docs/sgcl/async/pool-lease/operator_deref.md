[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md) › [lease](README.md)

# sgcl::async::pool\<T\>::lease::operator*, operator-\>

```cpp
T& operator*() noexcept;                 // (1)
T* operator->() noexcept;                // (2)
const T& operator*() const noexcept;     // (3)
const T* operator->() const noexcept;    // (4)
```

The resource the lease holds. The lease must hold one ([operator bool](operator_bool.md)).

## Parameters

None.

## Return value

- (1, 3) A reference to the resource.
- (2, 4) A pointer to it.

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
    async::pool<string> p([] { return string("db"); });
    auto l = p.get().wait();
    async::pool<string>::lease& conn = *l;
    println("{} {}", *conn, conn->size());
}
```

Output:

```text
db 2
```

## See also

- [operator bool](operator_bool.md): whether there is a resource
- [sgcl::async::pool\<T\>::lease](README.md)
