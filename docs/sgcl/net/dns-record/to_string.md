[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [record](README.md)

# sgcl::net::dns::record::to_string

```cpp
string to_string() const;
```

The record's master-file line: its name absolute, its TTL, `IN`, its type's mnemonic and its data in canonical
presentation, by tabs, as dig prints a record. Data that does not read for the type is written as it is.

## Parameters

None.

## Return value

The line.

## Complexity

Linear in the record's data.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::record r{.name = "@", .type = net::dns::type::txt, .ttl = 60, .data = "a b"};
    println("{}", r.to_string());
}
```

Output:

```text
.	60	IN	TXT	"a" "b"
```

## See also

- [parse](parse.md): a record of a line
- [sgcl::net::dns::record](README.md)
