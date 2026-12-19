[sgcl](../../README.md) › [slog](../README.md) › [attr_path](README.md)

# sgcl::slog::attr_path::operator[]

```cpp
string_view operator[](size_t i) const noexcept;
```

Returns the name of the `i`-th group the attribute is in, the outermost first: a view of the writing's stack, valid
for the call of the hook.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the group's place, less than [size](size.md)`()` |

## Return value

A `string_view` of the group's name, valid for the call of the hook.

## Complexity

Constant.

## Exceptions

None. An `i` past the size is undefined.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    auto show = [](const slog::attr_path& groups, const slog::attr& a) {
        if (string(a.key()) == "id") {
            for (size_t i : range(groups.size())) {
                println("{}", groups[i]);
            }
        }
        return decision<slog::attr>::allow();
    };
    slog::logger log(slog::options{.out = io::discard, .replace_attr = show});
    log.group("http").info("m", slog::group("req", "id", 7));
}
```

Output:

```text
http
req
```

## See also

- [size](size.md)
- [sgcl::slog::attr_path](README.md)
