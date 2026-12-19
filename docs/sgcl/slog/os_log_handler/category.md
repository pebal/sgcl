[sgcl](../../README.md) › [slog](../README.md) › [os_log_handler](README.md)

# sgcl::slog::os_log_handler::category

```cpp
const string& category() const noexcept;
```

Returns the category.

## Parameters

None.

## Return value

The category.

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
    println("{}", slog::os_log_handler("com.example.app").category());
}
```

Output:

```text
default
```

## See also

- [subsystem](subsystem.md)
- [sgcl::slog::os_log_handler](README.md)
