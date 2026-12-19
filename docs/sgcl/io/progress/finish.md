[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::finish

```cpp
void finish() noexcept;
```

Draws the last line and a new line after it, once, on a terminal; nothing is drawn after it.

## Parameters

None.

## Return value

None.

## Complexity

Constant: one write.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress bar(2);
    bar.add(2);
    bar.finish();
    bar.finish();  // once
    println("{}", bar.done());
}
```

Output:

```text
2
```

## See also

- [add](add.md)
- [sgcl::io::progress](README.md)
