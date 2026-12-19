[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tlsa](README.md)

# sgcl::net::dns::tlsa::to_record

```cpp
record to_record(string_view owner, uint32_t ttl) const;
```

The record at `owner`, `_<port>._<protocol>.<host>.`: a TLSA [record](../dns-record/README.md) with its data in
presentation form, for the service's zone.

## Parameters

| Parameter | Description |
|---|---|
| `owner` | the service's name |
| `ttl` | the record's TTL in seconds |

## Return value

The record.

## Complexity

Linear in the size of the data.

## Exceptions

`invalid_argument` when `owner` is not a domain name, or the data is empty.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto leaf = crypto::x509::certificate::from_pem(
        io::read_text("tests/net/tls_testdata/ecdsa.pem")).value();
    net::dns::record r = net::dns::tlsa::of(leaf).to_record("_25._tcp.mail.example.test.", 3600);
    println("{} {}", r.name, net::dns::tlsa::of(r)->matches(leaf));
}
```

Output:

```text
_25._tcp.mail.example.test. true
```

## See also

- [of](of.md)
- [tlsa](README.md)
