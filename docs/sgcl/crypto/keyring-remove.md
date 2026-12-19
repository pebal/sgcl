[sgcl](../README.md) › [crypto](README.md) › [keyring](keyring.md)

# sgcl::crypto::keyring::remove

```cpp
expected<void, error> remove(string_view service, string_view account);
```

Removes the item of `service` and `account` from the system's keyring: SecItemDelete on macOS, CredDeleteW on
Windows, the Secret Service's Delete of every item of the two attributes on Linux.

## Parameters

| Parameter | Description |
|---|---|
| `service` | the service: UTF-8 text, not empty, no NUL |
| `account` | the account of the service: UTF-8 text, not empty, no NUL |

## Return value

Nothing, or an [error](error/README.md): [errc::not_found](errc.md) when there was no item,
[errc::unavailable](errc.md) when the system's keyring is not there or refused, [errc::unsupported](errc.md) on the
thread of a simulated run.

## Complexity

A call of the system's keyring; on Linux a connection to the session bus and a few messages over it. None on the
thread of a simulated run.

## Exceptions

`invalid_argument` when `service` or `account` is empty, holds a NUL or is not UTF-8.

## Notes

On the thread of a run of [sgcl::sim](../sim/README.md), `remove` answers `errc::unsupported`, its `message()`
"keyring remove: a simulated run has no keyring", once the names are checked: it calls nothing of the system's
store. A thread outside the run removes from the system's keyring.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::keyring::set("org.sgcl.docs.remove", "carol",
                         crypto::secret_text("secret").as_span());
    println("{}", crypto::keyring::remove("org.sgcl.docs.remove", "carol").has_value());
    println("{}", crypto::keyring::remove("org.sgcl.docs.remove", "carol").error().message());
}
```

Output:

```text
true
keyring remove: OSStatus -25300 (The specified item could not be found in the keychain.)
```

## See also

- [keyring::set](keyring-set.md): a secret stored
- [sgcl::crypto::keyring](keyring.md)
