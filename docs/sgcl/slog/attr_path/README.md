[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::attr_path

```cpp
#include <sgcl/slog/record.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class attr_path;
}
```

`sgcl::slog::attr_path` is where an attribute stands when [options](../options.md)`::replace_attr` sees it: the names
of the groups it is in, the outermost first — a logger's [group](../logger/group.md), a [slog::group](../group/README.md),
a described type's field. Go's `ReplaceAttr` gets the same as a `[]string`. An attribute at the top of a record has an
empty path.

## Rules

- A view of the writing's own stack of names, valid for the call of the hook and kept by nothing: a hook that wants a
  name later copies it into a `string`.

## Member functions

| Function | Description |
|---|---|
| [size](size.md) | the number of groups |
| [empty](empty.md) | checks whether the attribute is at the top |
| [operator\[\]](operator_at.md) | the name of a group |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    auto in_req = [](const slog::attr_path& groups, const slog::attr&) {
        if (!groups.empty() && string(groups[0]) == "req") {
            return decision<slog::attr>::deny("");  // nothing of the request written
        }
        return decision<slog::attr>::allow();
    };
    slog::logger log(slog::options{.out = io::stdout, .replace_attr = in_req});
    log.info("served", slog::group("req", "id", 7, "path", "/a"), "status", 200);
}
```

Output:

```text
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=served status=200
```

## See also

- [options](../options.md): `replace_attr`
- [attr](../attr/README.md)
- [sgcl::slog](../README.md)
