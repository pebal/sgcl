[sgcl](../README.md) › [crypto](README.md) › [keyring](keyring.md)

# sgcl::crypto::keyring::set

```cpp
expected<void, error> set(string_view service, string_view account, span<const byte> secret);
```

Stores `secret` as the secret of `service` and `account` in the system's keyring, replacing the secret of an item
there was: SecItemAdd (SecItemUpdate when the item is there) on macOS, CredWriteW on Windows, the Secret Service's
CreateItem with `replace` on Linux. Any bytes, none included.

## Parameters

| Parameter | Description |
|---|---|
| `service` | the service: UTF-8 text, not empty, no NUL |
| `account` | the account of the service: UTF-8 text, not empty, no NUL |
| `secret` | the bytes to keep: a `secret_bytes`, a string, a buffer |

## Return value

Nothing, or an [error](error/README.md): [errc::unavailable](errc.md) with the system's words,
[errc::unsupported](errc.md) on the thread of a simulated run.

## Complexity

A call of the system's keyring; on Linux a connection to the session bus and a few messages over it. None on the
thread of a simulated run.

## Exceptions

`invalid_argument` when `service` or `account` is empty, holds a NUL or is not UTF-8.

## Notes

On the thread of a run of [sgcl::sim](../sim/README.md), `set` answers `errc::unsupported`, its `message()`
"keyring set: a simulated run has no keyring", once the names are checked: it calls nothing of the system's store and
reads nothing of `secret`. A thread outside the run stores in the system's keyring.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto first =
        crypto::keyring::set("org.sgcl.docs.set", "bob", crypto::secret_text("one").as_span());
    // replaces
    auto second =
        crypto::keyring::set("org.sgcl.docs.set", "bob", crypto::secret_text("two").as_span());
    println("{} {}", first.has_value(), second.has_value());
    auto secret = crypto::keyring::get("org.sgcl.docs.set", "bob");
    println("{}", string(reinterpret_cast<const char*>(secret->as_span().data()), secret->size()));
    crypto::keyring::remove("org.sgcl.docs.set", "bob");
}
```

Output:

```text
true true
two
```

## See also

- [keyring::get](keyring-get.md): the secret back
- [keyring::remove](keyring-remove.md): the item removed
- [sgcl::crypto::keyring](keyring.md)
