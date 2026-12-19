[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::to_keyring

```cpp
expected<void, error> to_keyring(string_view service, string_view account) const;
```

Stores the set in the system's keyring ([keyring](../keyring.md)) under `service` and `account`, replacing what was
there: after a [rotate](rotate.md) or a [retire](retire.md), the set the program reads back with
[from_keyring](from_keyring.md) next time. The item is built in a [secret_bytes](../secret_bytes/README.md), never in
managed memory.

## Parameters

| Parameter | Description |
|---|---|
| `service` | the keyring's service |
| `account` | the keyring's account |

## Return value

Nothing, or the [error](../error/README.md) of [keyring::set](../keyring-set.md): [errc::unavailable](../errc.md) when
there is no keyring, [errc::unsupported](../errc.md) on the thread of a simulated run, which has no keyring, nothing
stored; [errc::closed](../errc.md) after [close](close.md), nothing stored.

## Complexity

The keyring's call, and linear in the keys.

## Exceptions

`invalid_argument` for a service or an account the keyring does not take.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::from_keyring("org.sgcl.docs.sealer-rotate", "app");
    if (!keys) {
        println("{}", keys.error().message());
        return 1;
    }
    keys->rotate().to_keyring("org.sgcl.docs.sealer-rotate", "app");
    auto read = crypto::sealer::from_keyring("org.sgcl.docs.sealer-rotate", "app");
    println("{} keys", read->keys().size());
    crypto::keyring::remove("org.sgcl.docs.sealer-rotate", "app");
}
```

Output:

```text
2 keys
```

## See also

- [from_keyring](from_keyring.md): the reverse
- [export_keys](export_keys.md): the set as text under a wrapping key
- [sgcl::crypto::sealer](README.md)
