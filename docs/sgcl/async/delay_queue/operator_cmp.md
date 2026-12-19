[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::delay_queue)

```cpp
friend bool operator==(const delay_queue& a, const delay_queue& b) noexcept;
```

Checks whether `a` and `b` are handles of the same queue: the same state, made by one constructor and shared by
copying. Two queues made apart are never equal, whatever they hold. A hidden friend, found by the arguments' type alone;
`a != b` is rewritten to it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when `a` and `b` refer to the same queue, `false` otherwise.

## Complexity

Constant: a comparison of two words.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::delay_queue<int> retries;
    async::delay_queue<int> copy = retries;
    async::delay_queue<int> other;
    println("{} {}", retries == copy, retries != other);
}
```

Output:

```text
true true
```

## See also

- [operator=](operator_assign.md)
- [sgcl::async::delay_queue\<T\>](README.md)
