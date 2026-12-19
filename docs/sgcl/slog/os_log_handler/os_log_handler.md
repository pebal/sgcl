[sgcl](../../README.md) › [slog](../README.md) › [os_log_handler](README.md)

# sgcl::slog::os_log_handler::os_log_handler

```cpp
explicit os_log_handler(const string& subsystem, const string& category = "default") noexcept;    // (1)
os_log_handler(const os_log_handler& other) noexcept;                                             // (2), implicitly declared
```

1. A handler of the subsystem (by convention the program's reverse domain name, `com.example.app`) and a category
   (its part: `network`, `ui`), the log made now by `os_log_create`.
2. A copy: the same log.

## Parameters

| Parameter | Description |
|---|---|
| `subsystem` | the subsystem |
| `category` | the category, "default" by default |
| `other` | another handler |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::os_log_handler h("com.example.app", "network");
    println("{} {}", h.subsystem(), h.category());
}
```

Output:

```text
com.example.app network
```

## See also

- [subsystem](subsystem.md), [category](category.md)
- [sgcl::slog::os_log_handler](README.md)
