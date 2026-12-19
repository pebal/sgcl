[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::progress

```cpp
explicit progress(uint64_t total = 0, const progress_options& options = {}) noexcept;
```

A bar of the total, 0 when it is not known, drawn as the [progress_options](../progress_options.md) say; the clock of
its speed starts now, and the terminal's width is read now when the options give none.

## Parameters

| Parameter | Description |
|---|---|
| `total` | what is to be done: bytes, files, items; 0 for not known |
| `options` | the label, the units, the terminal, the interval, the width |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress files(250, {.label = "files", .bytes = false});
    println("{}", files.total());
}
```

Output:

```text
250
```

## See also

- [progress_options](../progress_options.md)
- [sgcl::io::progress](README.md)
