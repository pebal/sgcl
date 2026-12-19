[sgcl](../README.md) › [crypto](README.md) › [keyring](keyring.md)

# sgcl::crypto::keyring::get

```cpp
[[nodiscard]] expected<secret_bytes, error> get(string_view service, string_view account);
```

The secret of `service` and `account` in the system's keyring, as a [secret_bytes](secret_bytes/README.md):
SecItemCopyMatching on macOS, CredReadW on Windows, the Secret Service's SearchItems and GetSecret on Linux (a locked
item unlocked through the service's prompt first).

## Parameters

| Parameter | Description |
|---|---|
| `service` | the service: UTF-8 text, not empty, no NUL |
| `account` | the account of the service: UTF-8 text, not empty, no NUL |

## Return value

The secret, or an [error](error/README.md): [errc::not_found](errc.md) when there is no item of the service and the
account, [errc::unavailable](errc.md) when the system's keyring is not there or refused, [errc::unsupported](errc.md)
on the thread of a simulated run.

## Complexity

A call of the system's keyring; on Linux a connection to the session bus and a few messages over it. None on the
thread of a simulated run.

## Exceptions

`invalid_argument` when `service` or `account` is empty, holds a NUL or is not UTF-8.

## Notes

On the thread of a run of [sgcl::sim](../sim/README.md), `get` answers `errc::unsupported`, its `message()`
"keyring get: a simulated run has no keyring", once the names are checked: it calls nothing of the system's store,
so a run's answer never depends on the store of the account that started it. A thread outside the run reads the
system's keyring.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto missing = crypto::keyring::get("org.sgcl.docs.get", "nobody");
    println("{}", missing.error().code() == crypto::errc::not_found);
}
```

Output:

```text
true
```

## See also

- [keyring::set](keyring-set.md): a secret stored
- [secret_bytes](secret_bytes/README.md): what it gives
- [sgcl::crypto::keyring](keyring.md)
