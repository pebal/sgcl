[sgcl](../../README.md) › [slog](../README.md) › [os_log_handler](README.md)

# sgcl::slog::os_log_handler::subsystem

```cpp
const string& subsystem() const noexcept;
```

Returns the subsystem.

## Parameters

None.

## Return value

The subsystem.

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
    println("{}", slog::os_log_handler("com.example.app").subsystem());
}
```

Output:

```text
com.example.app
```

## See also

- [category](category.md)
- [sgcl::slog::os_log_handler](README.md)
