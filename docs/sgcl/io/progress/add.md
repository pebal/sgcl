[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::add

```cpp
void add(uint64_t n) noexcept;
```

Counts `n` more done, from any thread, and draws the line when the interval since the last draw has passed and the
stream is a terminal.

## Parameters

| Parameter | Description |
|---|---|
| `n` | how much more |

## Return value

None.

## Complexity

Constant; a draw is one write of the line.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress bar(100, {.bytes = false});
    bar.add(30);
    bar.add(12);
    println("{}", bar.done());
}
```

Output:

```text
42
```

## See also

- [set](set.md)
- [sgcl::io::progress](README.md)
