[sgcl](../../README.md) › [core](../README.md) › [mapper_error](README.md)

# sgcl::mapper_error::field

```cpp
const string& field() const noexcept;
```

Returns the name of the entry the error is of; for an index past the entries, `#` and the index.

## Parameters

None.

## Return value

The entry's name.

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
    println(view.get<int>(u, "name").error().field());
    println(view.get<string>(u, 3).error().field());
}
```

Output:

```text
name
#3
```

## See also

- [why](why.md), [detail](detail.md)
- [sgcl::mapper_error](README.md)
