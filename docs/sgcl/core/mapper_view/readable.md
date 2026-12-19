[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::readable

```cpp
bool readable(size_t i) const noexcept;
```

Returns whether the entry `i` has a getter: every entry of a view does; a [mapper](../mapper/README.md)'s entry
made with a setter alone (`{"password", set_password}`) does not, and the formats write nothing of it. An index
past the entries is not readable.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the entry's index, from 0 |

## Return value

`true` when the entry's value can be read.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct login {
    string user;
    string password_hash;
};

int main() {
    auto form = mapper<login>({
        {"user", &login::user, &login::user},
        {"password", [](login& l, const string& p) { l.password_hash = "#" + p; }},
    });
    println("{} {}", form.readable(0), form.readable(1));
    println("{} {}", form.writable(0), form.writable(1));
}
```

Output:

```text
true false
true true
```

## See also

- [mapper::writable](../mapper/writable.md): whether an entry has a setter
- [sgcl::mapper_view](README.md)
