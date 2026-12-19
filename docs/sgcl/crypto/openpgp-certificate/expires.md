[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::expires

```cpp
optional<time::datetime> expires() const;
```

Returns when the primary key expires, its creation time and the key expiration time of its binding, or `nullopt` for
a key that does not expire.

## Parameters

None.

## Return value

The time, or `nullopt`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace std::chrono_literals;
using namespace sgcl;

int main() {
    auto never = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    println("{}", never.public_certificate().expires().has_value());

    auto year = crypto::openpgp::secret_key::generate(
        {.user_ids = {"Ada <ada@example.org>"}, .expires_in = 365 * 24h});
    auto cert = year.public_certificate();
    println("{}", *cert.expires() - cert.created());
}
```

Output:

```text
false
8760h0m0s
```

## See also

- [created](created.md): when it was made
- [usable_for_signing](usable_for_signing.md): alive at a time
- [sgcl::crypto::openpgp::certificate](README.md)
