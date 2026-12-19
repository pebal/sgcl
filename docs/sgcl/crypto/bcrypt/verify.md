[sgcl](../../README.md) › [crypto](../README.md) › [bcrypt](README.md)

# sgcl::crypto::bcrypt::verify

```cpp
[[nodiscard]] static expected<void, error> verify(span<const byte> password,                      // (1)
                                                  string_view hash) noexcept;
[[nodiscard]] static expected<void, error> verify(span<const byte> password,                      // (2)
                                                  string_view hash, const limits& l) noexcept;
```

Whether `password` is the one `hash` was made from, Go's `bcrypt.CompareHashAndPassword`: the cost and the salt read
from the hash, the password hashed again and the two compared in constant time. `$2a$`, `$2b$` and `$2y$` are read,
at any cost from 4 to 31; the first 72 bytes of the password count, as in every implementation.

1. At any cost the format takes.
2. At a cost up to `l.max_cost` ([limits](../bcrypt-limits.md)): a hash that asks more is refused before a round is
   run. What a program that verifies hashes from users (an import, an uploaded file) calls, with the cost its own
   hashes use.

The result is success or the reason it is not: a wrong password is an error too, so that `if (!bcrypt::verify(…))`
rejects every case — `errc::authentication` for another password, `errc::malformed` for a string that is not a bcrypt
hash, `errc::unsupported` for `$2$` and `$2x$` and for a cost past `l.max_cost`.

## Parameters

| Parameter | Description |
|---|---|
| `password` | the password given, bytes (a text through `as_span()`) |
| `hash` | the stored hash |
| `l` | the largest cost the hash may have ([limits](../bcrypt-limits.md)) |

## Return value

Success when the password matches; otherwise a [crypto::error](../error/README.md) with `errc::authentication`,
`errc::malformed` or `errc::unsupported`. `[[nodiscard]]`: a check whose result is dropped was never made.

## Complexity

Linear in 2^cost of the hash.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string stored = "$2a$05$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW";
    println("{}", bool(crypto::bcrypt::verify(crypto::secret_text("U*U").as_span(), stored)));
    println("{}", crypto::bcrypt::verify(crypto::secret_text("U*U*").as_span(), stored)
                      .error()
                      .message());
    println("{}", crypto::bcrypt::verify(crypto::secret_text("U*U").as_span(), "$2a$05$")
                      .error()
                      .message());
}
```

Output:

```text
true
sgcl::crypto::bcrypt: the password does not match
sgcl::crypto::bcrypt: not a bcrypt hash
```

A hash that asks more than the program's own, under (2):

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string stored = "$2a$05$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW";
    println("{}", bool(crypto::bcrypt::verify(crypto::secret_text("U*U").as_span(), stored,
                                              {.max_cost = 5})));
    println("{}",
            crypto::bcrypt::verify(crypto::secret_text("U*U").as_span(), stored, {.max_cost = 4})
                .error()
                .message());
}
```

Output:

```text
true
sgcl::crypto::bcrypt: a cost past the limit verify was given
```

## See also

- [generate](generate.md): the hash
- [cost](cost.md): the cost of a hash
- [limits](../bcrypt-limits.md): the largest cost verify takes
- [sgcl::crypto::bcrypt](README.md)
