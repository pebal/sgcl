[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [validator](README.md)

# sgcl::net::dns::validator::validator

```cpp
validator();                             // (1)
explicit validator(const options& o);    // (2)
validator(const validator&) noexcept;    // (3), implicitly declared
```

1. The root's anchors (KSK-2017, 20326, and KSK-2024, 38696, IANA's), a cache of its own, the servers of
   `/etc/resolv.conf` for its fetches.
2. The anchors, the negative anchors, the servers or the fetch and the cache's size of `o`
   ([validator::options](../dns-validator-options.md)); empty anchors are the root's.
3. The same validator: a copy of the handle, sharing the cache. A move copies it too: a moved-from validator is the
   same validator.

## Parameters

| Parameter | Description |
|---|---|
| `o` | what it is made with |

## Complexity

Linear in the anchors.

## Exceptions

- (2) `invalid_argument` for an anchor that is neither a DS nor a DNSKEY or does not read, a negative anchor that is
  not a domain name, or servers of `o.dns` that are none.
- (1, 3) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::validator root;
    println("{}", bool(root));
    try {
        net::dns::record a = net::dns::record::parse("a.test. A 192.0.2.1").value();
        net::dns::validator wrong({.trust_anchors = {a}});
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true
sgcl::net::dns::validator: a trust anchor neither DS nor DNSKEY, or one that does not read: a.test.	3600	IN	A	192.0.2.1
```

## See also

- [validator::options](../dns-validator-options.md)
- [validator](README.md)
