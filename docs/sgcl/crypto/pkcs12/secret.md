[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::secret

```cpp
secret_bytes secret(size_t i) const;                      // (1)
optional<secret_bytes> secret(string_view name) const;    // (2)
```

A secret's bytes (an AES or HMAC key), a copy:

1. the `i`-th secret bag's;
2. the first of the friendlyName `name`, compared case-sensitively.

The handle keeps the secrets in plain memory of its own, beside the key, zeroed by [close](close.md) or, without
it, when the collector takes the last copy's state; each call gives a copy the caller holds, a
[secret_bytes](../secret_bytes/README.md) that keeps up to 64 bytes in itself and more in a block of plain memory of its
own.

## Parameters

| Parameter | Description |
|---|---|
| `i` | (1) the bag's place, below [secret_count](secret_count.md) |
| `name` | (2) the friendlyName (Java's alias) |

## Return value

- (1) The bytes, in a [secret_bytes](../secret_bytes/README.md).
- (2) The bytes, or `nullopt` when no secret has that name.

## Complexity

- (1) Linear in the secret's size.
- (2) Linear in the number of secrets and the secret's size.

## Exceptions

- (1) `std::out_of_range` for `i` at or past [secret_count](secret_count.md) of an open file.
- (1–2) `std::logic_error` after [close](close.md) and when called from a destructor the collector runs while the
  file's state dies in the same sweep. It is answered before anything else of the file is read: (1) of a closed file
  throws it for `i` past [secret_count](secret_count.md) too, not `std::out_of_range`.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto aes = crypto::random::secret(32);
    crypto::pkcs12::secret_entry entries[] = {
        {.name = "payments", .algorithm = "2.16.840.1.101.3.4.1", .value = aes.clone()},
    };
    const crypto::secret_text password("changeit");
    auto file = crypto::pkcs12::encode_secrets(entries, password.as_span());

    auto store = crypto::pkcs12::parse(file, password.as_span());
    println("{} {} {}", store->secret_count(), store->secret_name(0), store->secret_algorithm(0));
    auto key = store->secret("payments");
    println("{}", key && *key == aes);
}
```

Output:

```text
1 payments 2.16.840.1.101.3.4.1
true
```

## See also

- [secret_name](secret_name.md), [secret_algorithm](secret_algorithm.md)
- [encode_secrets](encode_secrets.md): a store written
- [sgcl::crypto::pkcs12](README.md)
