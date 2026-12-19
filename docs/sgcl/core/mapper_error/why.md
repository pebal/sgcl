[sgcl](../../README.md) › [core](../README.md) › [mapper_error](README.md)

# sgcl::mapper_error::why

```cpp
reason why() const noexcept;
```

Returns why the entry was not read or written ([reason](../mapper_error-reason.md)).

## Parameters

None.

## Return value

The reason.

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

struct user {
    string name;
};

int main() {
    auto view = mapper_view<user>({{"name", &user::name}});
    user u{"Ala"};
    auto r = view.get<string>(u, "nick");
    println("{}", r.error().why() == mapper_error::reason::unknown_field);
}
```

Output:

```text
true
```

## See also

- [message](message.md): the reason as a text
- [sgcl::mapper_error](README.md)
