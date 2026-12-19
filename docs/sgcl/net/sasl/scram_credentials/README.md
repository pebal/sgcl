[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md)

# sgcl::net::sasl::scram_credentials

```cpp
#include <sgcl/net/sasl.h>

namespace sgcl::net::sasl {
    struct scram_credentials {
        scram_hash hash = scram_hash::sha256;
        vector<byte> salt;
        uint32_t iterations = 4096;
        crypto::secret_bytes stored_key;
        crypto::secret_bytes server_key;

        scram_credentials() = default;
        scram_credentials(const scram_credentials& other);
        scram_credentials& operator=(const scram_credentials& other);
        scram_credentials(scram_credentials&&) noexcept = default;
        scram_credentials& operator=(scram_credentials&&) noexcept = default;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::sasl::scram_credentials` is what a server keeps of a user's password for SCRAM (RFC 5802 §3): the salt, the
iterations of PBKDF2, StoredKey (the hash of the key a client proves it has) and ServerKey (what the server signs
with). Neither gives the password back, nor lets one log in by itself; [to_string](to_string.md) and
[parse](parse.md) carry them in RFC 5803's text. The two keys are derived keys, secrets, so they are
[crypto::secret_bytes](../../../crypto/secret_bytes/README.md), in storage that zeroes their bytes when it lets go of
them; the salt and the iterations are not secret.

## Rules

- **Made by name.** The struct is no aggregate: it is made by [derive](derive.md) or [parse](parse.md), or
  default-constructed and filled field by field (`c.salt = …; c.stored_key = …;`), never by designated initializers.
- **A copy clones the keys.** A copy holds a copy of each key in storage of its own, zeroed when it goes, as a
  struct holding a secret copies it along; it may allocate (the salt's `vector`), so it is not `noexcept`. A move
  takes the keys over, `noexcept`, and leaves the source's keys empty.
- **Where it lives.** The keys of the hash's size (20 or 32 bytes) lie in the struct itself. On the stack they are
  gone when its scope ends. Kept in a managed object — a container, the closure of a server's lookup — they lie in
  managed memory until the collection that finds that object dead: keep the credentials on the stack, and let a
  lookup make them each time it is asked, with [parse](parse.md) of the stored text or from wherever the program
  keeps them. A [scram_server](../scram_server/README.md) moves the keys it is given into plain memory of its own.

## Member objects

| Member | Description |
|---|---|
| `hash` | the mechanism's hash; SHA-256 by default |
| `salt` | the salt, random |
| `iterations` | PBKDF2's iterations; 4096 by default |
| `stored_key` | H(HMAC(SaltedPassword, "Client Key")), a [secret_bytes](../../../crypto/secret_bytes/README.md) |
| `server_key` | HMAC(SaltedPassword, "Server Key"), a [secret_bytes](../../../crypto/secret_bytes/README.md) |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | empty credentials of SHA-256 and 4096 iterations; the copy, which clones the keys; the move |
| `operator=` | the copy, which clones the keys; the move |
| [derive](derive.md) | the credentials of a password |
| [to_string](to_string.md) | RFC 5803's text |
| [parse](parse.md) | credentials of that text |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    auto c = net::sasl::scram_credentials::derive("pencil");
    println("{} {} {}", c.salt.size(), c.stored_key.size(),
            c.to_string().as_string_view().starts_with("SCRAM-SHA-256$4096:"));
}
```

Output:

```text
16 32 true
```

## See also

- [scram_server](../scram_server/README.md)
- [crypto::secret_bytes](../../../crypto/secret_bytes/README.md)
- [sasl](../README.md)
