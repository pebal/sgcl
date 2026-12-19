[sgcl](../../README.md) › [core](../README.md) › [decision](README.md)

# sgcl::decision\<T\>::allow

```cpp
static decision allow() noexcept(std::is_nothrow_default_constructible_v<T>);    // (1)
static decision<void> allow() noexcept;                                          // (2), decision<void>
```

The decision that lets the subject go on as it is: `verdict::allow`, every other field as a default-constructed
decision has it. What a hook returns when it has no objection; a decision made without a factory, `decision<T>()`,
is the same.

## Parameters

None.

## Return value

A decision of `verdict::allow`, its `value` `T{}`, `reason` and `rule` empty, `code` 0.

## Complexity

Constant: `T`'s default construction.

## Exceptions

- (1) What the default constructor of `T` throws; none when it is noexcept.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto d = decision<int>::allow();
    println("{} {} {}", d.verdict == verdict::allow, d.value, d.code);
}
```

Output:

```text
true 0 0
```

## See also

- [deny](deny.md): the subject refused
- [replace](replace.md): the subject replaced
- [decision](README.md)
