[sgcl](../../README.md) › [encoding](../README.md) › [json_path](README.md)

# sgcl::encoding::json_path::to_string

```cpp
string to_string() const noexcept;
```

The query as it was given to [parse](parse.md), white space and all.

## Parameters

None.

## Return value

The text of the query; `$` for the default one.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::json_path("$.a[ ?@ > 1 ]").to_string());
}
```

Output:

```text
$.a[ ?@ > 1 ]
```

## See also

- [parse](parse.md)
- [sgcl::encoding::json_path](README.md)
