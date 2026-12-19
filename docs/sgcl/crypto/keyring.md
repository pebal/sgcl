[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::keyring

```cpp
#include <sgcl/crypto/keyring.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::keyring {
    expected<void, error> set(string_view service, string_view account,
                              span<const byte> secret);
    expected<secret_bytes, error> get(string_view service, string_view account);
    expected<void, error> remove(string_view service, string_view account);
}
```

`sgcl::crypto::keyring` is the keyring of the system the user is logged into: a program's secrets — an OAuth refresh
token, a password, an API key — kept by the system under a service and an account, where a file in plain text is
what a program does otherwise. It is what Python's `keyring`, QtKeychain and Go's `go-keyring` are: on macOS the
Keychain's generic passwords, on Windows Credential Manager's generic credentials, on Linux and the BSDs the Secret
Service of the desktop (GNOME Keyring, KeePassXC, KWallet's bridge) over the session D-Bus. Three calls and no handle:
a keyring holds nothing a program keeps between them.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **The names are the program's**: a service (a reverse domain name, `com.example.tool`, or the program's name) and an
  account, each UTF-8 text, not empty and without NUL; anything else is `std::invalid_argument`, a broken contract.
- **The layout is Python keyring's**, so the two read each other's items: on Windows the target `account@service` and
  the user name `account`; on Linux the attributes `service` and `username` in the default collection; on macOS the
  Keychain's `kSecAttrService` and `kSecAttrAccount`. On Windows a service with an `@` or a `%` has them as `%40` and
  `%25` in the target, so that (service "a@b", account "c") and (service "b", account "c@a") are two items; Python
  keyring writes such a service as it is, one target for both, so an item of such a service stored by one is not
  found by the other. The secret is bytes as they are: an item Python stored on
  Windows (UTF-16) reads as its UTF-16 bytes.
- **The secret never passes through managed memory**: it goes in as a `span<const byte>` read during the call (a
  [secret_bytes](secret_bytes/README.md), a [secret_text](secret_text/README.md)'s `as_span()`, a buffer) and comes
  out as a `secret_bytes`; the client's own buffers of the D-Bus messages and Credential Manager's blob are zeroed
  before they are freed, a D-Bus buffer that grows zeroing the block it leaves too, and the piece of the stack a reply
  is read through is zeroed when the read ends, a reply the bus cut short included.
- **The calls wait.** The system may ask the user: a locked keyring, an item another program made, the Secret
  Service's prompt (the client waits for its answer five minutes at most). In a task, a call goes through
  [async::spawn_blocking](../async/spawn_blocking.md).
- **Errors** are [errc::not_found](errc.md) (no item of the service and the account) and
  [errc::unavailable](errc.md) (no keyring: no session bus, no Secret Service on it, a prompt dismissed, the
  system's refusal), with the system's own words in `message()`.
- **A simulated run has no keyring.** On the thread of a run of [sgcl::sim](../sim/README.md) the three calls answer
  [errc::unsupported](errc.md), `message()` "keyring set: a simulated run has no keyring" (`get`, `remove` alike),
  once the names are checked (a broken name is still `std::invalid_argument`): nothing of the system's store is
  called, so a run neither changes the store of the account that started it nor depends on it, and nothing of a
  secret given to `set` is read. A thread outside the run, while it goes on or after it, uses the system's keyring as
  any program does. A machine of a run has no store of its own.
- **The platforms.** macOS's Keychain is tested here. Windows' Credential Manager and the Secret Service of Linux are
  written from their documentation and run on those systems later; the Secret Service's client and its D-Bus are
  tested here against a bus of the test's own (dbus-daemon) and a service written for the test.

## Non-member functions

| Function | Description |
|---|---|
| [keyring::get](keyring-get.md) | the secret of a service and an account |
| [keyring::remove](keyring-remove.md) | the item of a service and an account removed |
| [keyring::set](keyring-set.md) | the secret of a service and an account stored, replacing one there was |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a token a command-line tool keeps between its runs
    auto stored = crypto::keyring::set("org.sgcl.docs.keyring", "alice",
                                       crypto::secret_text("refresh-token").as_span());
    if (!stored) {
        println("{}", stored.error().message());
        return 1;
    }
    auto token = crypto::keyring::get("org.sgcl.docs.keyring", "alice");
    println("{} bytes", token->size());
    crypto::keyring::remove("org.sgcl.docs.keyring", "alice");
    println("{}", crypto::keyring::get("org.sgcl.docs.keyring", "alice").error().message());
}
```

Output:

```text
13 bytes
keyring get: OSStatus -25300 (The specified item could not be found in the keychain.)
```

## See also

- [secret_bytes](secret_bytes/README.md): what a secret comes back in
- [read_secret](read_secret.md): a secret from a file instead
- [The module](README.md)
