[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::add

```cpp
metadata& add(const string& key, const string& value);
```

Appends a field: the key's values so far kept, this one after them (Go's `MD.Append`). The key is taken in lower case.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key: 0-9 a-z `_` `-` `.`, not ending in `-bin` |
| `value` | printable ASCII, the space included |

## Return value

`*this`.

## Complexity

Linear in the key and the value.

## Exceptions

- `invalid_argument` for a key empty or outside 0-9 a-z `_` `-` `.` (a capital is taken as its lower case), for a key that ends in `-bin` ([add_binary](add_binary.md) takes bytes), and for a value outside printable ASCII.

The metadata is left as it was.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    m.add("Accept-Language", "pl").add("accept-language", "en");
    for (auto& v : m.get_all("accept-language")) {
        println("{}", v);
    }
}
```

Output:

```text
pl
en
```

## See also

- [set](set.md): the key's values replaced
- [add_binary](add_binary.md): bytes
- [sgcl::net::grpc::metadata](README.md)
