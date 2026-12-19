[sgcl](../../README.md) › [slog](../README.md) › [attr_path](README.md)

# sgcl::slog::attr_path::size

```cpp
size_t size() const noexcept;
```

Returns the number of groups the attribute is in: 0 at the top of a record.

## Parameters

None.

## Return value

The number of groups.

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
    auto depth = [](const slog::attr_path& groups, const slog::attr& a) {
        if (string(a.key()) == "x") {
            println("x in {} groups", groups.size());
        }
        return decision<slog::attr>::allow();
    };
    slog::logger log(slog::options{.out = io::discard, .replace_attr = depth});
    log.group("app").info("m", "x", 1, slog::group("a", slog::group("b", "x", 2)));
}
```

Output:

```text
x in 1 groups
x in 3 groups
```

## See also

- [empty](empty.md), [operator\[\]](operator_at.md)
- [sgcl::slog::attr_path](README.md)
