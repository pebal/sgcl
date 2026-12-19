[sgcl](../../README.md) › [encoding](../README.md) › [email](../email/README.md) › [part](README.md)

# sgcl::encoding::email::part::header_all

```cpp
vector<string> header_all(string_view name) const;                              // (1)
vector<string> header_all(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

Every value of the field `name`, in their order, each as [header](header.md) gives it: a plain one-line value read
from the wire as its own kept string, the same object, a string made for any other
([How it works](header.md#how-it-works)).

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

The values.

## Complexity

Linear in the size of the head.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::email::part p("text/plain", "x");
    p.add_header("X-Tag", "a").add_header("X-Tag", "b");
    println("{}", p.header_all("x-tag").size());
}
```

Output:

```text
2
```

## See also

- [set_header](set_header.md)
- [part](README.md)
