[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::header_all

```cpp
vector<string> header_all(string_view name) const;                              // (1)
vector<string> header_all(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

Every value of the field `name`, in their order: Received, the fields that come more than once. Each is as
[header](header.md) gives it: a plain one-line value read from the wire as its own kept string, the same object, a
string made for any other ([How it works](header.md#how-it-works)).

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

The values; empty when there is none.

## Complexity

Linear in the number of fields and the size of the values.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto m = encoding::email::parse("Received: from a\r\nReceived: from b\r\n\r\n").value();
    for (auto& r : m.header_all("received")) {
        println("{}", r);
    }
}
```

Output:

```text
from a
from b
```

## See also

- [header](header.md)
- [add_header](add_header.md)
- [email](README.md)
