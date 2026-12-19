[sgcl](../../README.md) › [core](../README.md) › [mapper_error](README.md)

# sgcl::operator== (sgcl::mapper_error)

```cpp
friend bool operator==(const mapper_error&, const mapper_error&) noexcept = default;
```

Compares two errors: equal when their reasons, their entries' names and their words are. `!=` is its negation. A
hidden friend, found by the arguments' type.

## Parameters

| Parameter | Description |
|---|---|
| (unnamed) | the errors to compare |

## Return value

`true` when the three fields are equal.

## Complexity

Linear in the names and the words.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
};

int main() {
    auto view = mapper_view<user>({{"name", &user::name}});
    user u;
    mapper_error missing(mapper_error::reason::unknown_field, "nick");
    println("{}", view.get<string>(u, "nick").error() == missing);
}
```

Output:

```text
true
```

## See also

- [sgcl::mapper_error](README.md)
