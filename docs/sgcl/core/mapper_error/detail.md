[sgcl](../../README.md) › [core](../README.md) › [mapper_error](README.md)

# sgcl::mapper_error::detail

```cpp
const string& detail() const noexcept;
```

Returns the words of a setter's refusal: the error of the `expected<void, string>` it returned. Empty for a setter
that returned `false`, and for the other reasons.

## Parameters

None.

## Return value

The setter's words, or an empty string.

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

struct age {
    int years = 0;
};

int main() {
    auto m = mapper<age>({
        {"years", [](age& a, int v) -> expected<void, string> {
             if (v < 0) {
                 return unexpected(string("a negative age"));
             }
             a.years = v;
             return {};
         }},
    });
    age a;
    println(m.set(a, "years", -3).error().detail());
}
```

Output:

```text
a negative age
```

## See also

- [message](message.md): the field and the words together
- [sgcl::mapper_error](README.md)
