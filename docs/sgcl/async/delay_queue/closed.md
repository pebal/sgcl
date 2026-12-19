[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::closed

```cpp
bool closed() const noexcept;
```

Checks whether the queue is closed. A closed queue may still hold elements due at the close; [size](size.md) says how
many.

## Parameters

None.

## Return value

`true` after [close](close.md), `false` before.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::delay_queue<int> q;
    println("{}", q.closed());
    q.close();
    println("{}", q.closed());
}
```

Output:

```text
false
true
```

## See also

- [close](close.md)
- [sgcl::async::delay_queue\<T\>](README.md)
