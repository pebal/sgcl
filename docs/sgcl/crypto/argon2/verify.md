[sgcl](../../README.md) › [crypto](../README.md) › [argon2](README.md)

# sgcl::crypto::argon2::verify

```cpp
[[nodiscard]] static expected<void, error> verify(span<const byte> password, string_view phc,    // (1)
                                                  span<const byte> secret = {}) noexcept;
[[nodiscard]] static expected<void, error> verify(span<const byte> password, string_view phc,    // (2)
                                                  span<const byte> secret,
                                                  const limits& l) noexcept;
```

Whether `password` is the one the PHC string `phc` was made from: the variant, the costs and the salt read from the
string, the hash computed again and compared with the string's in constant time. Any of the three variants is read,
of version 19 (0x13), with a salt and a hash of any length the format allows, so strings of other programs and of other
costs verify. `secret` is the pepper [generate](generate.md) was given, if any.

1. Under the default [limits](../argon2-limits.md): 256 MiB of memory, 10 passes, 255 lanes, the module's cap on a
   derivation that comes with data. What [generate](generate.md) makes by default (64 MiB, 3 passes) verifies under
   them.
2. Under the caller's [limits](../argon2-limits.md): a string that asks more is refused before anything is allocated.
   What a program calls whose own hashes ask more than the defaults, raising them for the strings it trusts, and one
   that verifies strings from users (an import, a tenant's hashes) with the costs its own hashes use. No limit lets a
   string past the format's own caps (4 GiB of memory, 2^16 passes, 255 lanes).

The result is success or the reason it is not: a wrong password is an error too, so that `if (!argon2::verify(…))`
rejects every case, and a check that is not one cannot be mistaken for a mismatch: `errc::authentication` is another
password, `errc::malformed` a string that is not Argon2's, `errc::unsupported` another version or costs past what a
stored string may ask (4 GiB of memory, 2^16 passes, 255 lanes) or past the limits, the message naming the limit
(`limits::max_memory`), refused before anything is allocated. A
password or a secret longer than 2^32 - 1 bytes is `errc::authentication`: RFC 9106 hashes none, so no string was
made of it.

## Parameters

| Parameter | Description |
|---|---|
| `password` | the password given, bytes (a text through `as_span()`) |
| `phc` | the stored string |
| `secret` | the pepper the string was made with; empty by default |
| `l` | the most the string's costs may ask ([limits](../argon2-limits.md)); in (1) the defaults, 256 MiB and 10 passes |

## Return value

Success when the password matches; otherwise a [crypto::error](../error/README.md) with `errc::authentication`,
`errc::malformed` or `errc::unsupported`. `[[nodiscard]]`: a check whose result is dropped was never made.

## Complexity

As [derive](derive.md) with the string's costs.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string stored = "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    println("{}", bool(crypto::argon2::verify(crypto::secret_text("password").as_span(), stored)));

    auto wrong = crypto::argon2::verify(crypto::secret_text("passw0rd").as_span(), stored);
    println("{}", wrong.error().message());

    auto broken =
        crypto::argon2::verify(crypto::secret_text("password").as_span(), "$argon2id$v=19$m=65536");
    println("{}", broken.error().message());
}
```

Output:

```text
true
sgcl::crypto::argon2: the password does not match
sgcl::crypto::argon2: not a PHC string of Argon2
```

A string that asks more than the program's own hashes, under (2):

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string stored = "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    auto r = crypto::argon2::verify(crypto::secret_text("password").as_span(), stored, {},
                                    {.max_memory = 19456});
    println("{}", r.error().message());
}
```

Output:

```text
sgcl::crypto::argon2: memory past limits::max_memory
```

## See also

- [generate](generate.md): the string
- [limits](../argon2-limits.md): what a string may ask
- [constant_time](../constant_time/README.md): the comparison it makes
- [sgcl::crypto::argon2](README.md)
