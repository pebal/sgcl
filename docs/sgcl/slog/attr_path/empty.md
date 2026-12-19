[sgcl](../../README.md) › [slog](../README.md) › [attr_path](README.md)

# sgcl::slog::attr_path::empty

```cpp
bool empty() const noexcept;
```

Checks whether the attribute stands at the top of the record, in no group: `size() == 0`.

## Parameters

None.

## Return value

`true` when the path names no group.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    auto top_only = [](const slog::attr_path& groups, const slog::attr&) {
        return groups.empty() ? decision<slog::attr>::allow() : decision<slog::attr>::deny("");
    };
    slog::logger log(slog::options{.out = io::stdout, .replace_attr = top_only});
    log.info("m", "a", 1, slog::group("g", "b", 2));
}
```

Output:

```text
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=m a=1
```

## See also

- [size](size.md)
- [sgcl::slog::attr_path](README.md)
