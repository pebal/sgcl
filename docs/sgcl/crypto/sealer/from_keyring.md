[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::from_keyring

```cpp
static expected<sealer, error> from_keyring(string_view service, string_view account);
```

Returns the set kept in the system's keyring ([keyring](../keyring.md)) under `service` and `account`, or, when there
is none, a new one from [generate](generate.md), stored there before it is returned: one call gives a program its keys
on the first run and the same keys on every run after. The item holds every key with its id and its time, in plain
memory on its way.

## Parameters

| Parameter | Description |
|---|---|
| `service` | the keyring's service, the program's name |
| `account` | the keyring's account |

## Return value

The set, or an [error](../error/README.md): [errc::unavailable](../errc.md) when there is no keyring (the
[keyring](../keyring.md)'s errors), [errc::unsupported](../errc.md) on the thread of a simulated run, which has no
keyring (no set generated, nothing stored), [errc::malformed](../errc.md) when the item is not a key set.

## Complexity

The keyring's call, and linear in the keys.

## Exceptions

`invalid_argument` for a service or an account the keyring does not take (empty, or with a NUL).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto first = crypto::sealer::from_keyring("org.sgcl.docs.sealer", "app");
    if (!first) {
        println("{}", first.error().message());
        return 1;
    }
    auto again = crypto::sealer::from_keyring("org.sgcl.docs.sealer", "app");
    println("{}", again->keys()[0].id == first->keys()[0].id);
    crypto::keyring::remove("org.sgcl.docs.sealer", "app");
}
```

Output:

```text
true
```

## See also

- [to_keyring](to_keyring.md): the set stored, after a rotation
- [keyring](../keyring.md): the system's keyring
- [sgcl::crypto::sealer](README.md)
