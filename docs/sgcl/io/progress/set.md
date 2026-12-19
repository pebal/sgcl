[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::set

```cpp
void set(uint64_t done) noexcept;
```

Sets the count done, from any thread, and draws as [add](add.md) does: for work that knows where it is (a position in a
file).

## Parameters

| Parameter | Description |
|---|---|
| `done` | the count |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress bar(1000, {.bytes = false});
    bar.set(750);
    println("{}", bar.line(40).as_string_view().find("75%") != std::string_view::npos);
}
```

Output:

```text
true
```

## See also

- [add](add.md)
- [sgcl::io::progress](README.md)
