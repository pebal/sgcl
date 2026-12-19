[sgcl](../README.md) › [io](README.md)

# sgcl::io::progress_options

```cpp
#include <sgcl/io/progress.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct progress_options {
        string label;
        bool bytes = true;
        int fd = 2;
        duration interval = std::chrono::milliseconds(100);
        int columns = 0;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

How a [progress](progress/README.md) bar is drawn.

## Member objects

| Field | Description |
|---|---|
| `label` | the text before the bar, its controls (ESC, BEL, the C1 controls, the controls of bidirectional text) drawn as `\xHH` so that a name from elsewhere cannot move the cursor or set the title; none by default |
| `bytes` | the counts as bytes (KiB, MiB and a speed per second), else as plain numbers; bytes by default |
| `fd` | the terminal it draws on; standard error by default, so that the program's output stays its own |
| `interval` | the least time between two draws; 100 ms by default |
| `columns` | the width of the line; 0, the default, is the terminal's |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress_options o = {.label = "unpacking", .bytes = false};
    println("{} {}", o.label, o.fd);
}
```

Output:

```text
unpacking 2
```

## See also

- [progress](progress/README.md)
