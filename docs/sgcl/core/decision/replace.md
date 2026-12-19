[sgcl](../../README.md) › [core](../README.md) › [decision](README.md)

# sgcl::decision\<T\>::replace

```cpp
static decision replace(T value)                              // (1)
    noexcept(std::is_nothrow_default_constructible_v<T> &&
             std::is_nothrow_move_assignable_v<T>);
static decision<void> replace() noexcept;                     // (2), decision<void>
```

1. The decision that replaces the subject by `value`: `verdict::replace`, the value moved in. The module goes on
   with the new subject — the new recipients of a message, the new path of a request, the new records of an answer.
2. The decision that says the hook has changed the subject in place through its setters, as `decision<void>` is
   for: the module goes on with the subject as the hook left it.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the new subject, taken by value: a copy of an lvalue, or moved |

## Return value

A decision of `verdict::replace` with the value (1), `reason` and `rule` empty, `code` 0.

## Complexity

Constant: `T`'s default construction and one move assignment.

## Exceptions

- (1) What the default constructor or the move assignment of `T` throws; none when they are noexcept.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    map<string, vector<string>> aliases = {{"team@example.com", {"ann@example.com", "bob@example.com"}}};
    auto expand = [&](const string& rcpt) {
        if (auto it = aliases.find(rcpt); it != aliases.end()) {
            return decision<vector<string>>::replace(it->second);
        }
        return decision<vector<string>>::allow();
    };
    for (auto& to : expand("team@example.com").value) {
        println("{}", to);
    }
}
```

Output:

```text
ann@example.com
bob@example.com
```

## See also

- [allow](allow.md): the subject let through
- [deny](deny.md): the subject refused
- [decision](README.md)
