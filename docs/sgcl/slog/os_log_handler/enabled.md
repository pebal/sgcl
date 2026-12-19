[sgcl](../../README.md) › [slog](../README.md) › [os_log_handler](README.md)

# sgcl::slog::os_log_handler::enabled

```cpp
bool enabled(slog::level l) const noexcept;
```

Checks whether the system keeps records of the level now (`os_log_type_enabled`): debug and info only when the subsystem
is configured so or a `log stream --level debug` is reading. A logger asks it before it makes a record, so a debug
record nobody keeps costs no text.

## Parameters

| Parameter | Description |
|---|---|
| `l` | the level |

## Return value

Whether a record of it would be kept.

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
    slog::os_log_handler h("com.example.app");
    println("{}", h.enabled(slog::level::error));
}
```

Output:

```text
true
```

## See also

- [handle](handle.md)
- [sgcl::slog::os_log_handler](README.md)
