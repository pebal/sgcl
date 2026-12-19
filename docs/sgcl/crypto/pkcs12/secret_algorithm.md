[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::secret_algorithm

```cpp
string secret_algorithm(size_t i) const;
```

The OID of the `i`-th secret's algorithm, as the bag's PrivateKeyInfo names it: `2.16.840.1.101.3.4.1` for AES,
`1.2.840.113549.2.9` for HMAC-SHA-256 (`.7` SHA-1, `.8` SHA-224, `.10` SHA-384, `.11` SHA-512). For a secret bag of
another type than Java's, the bag's secretTypeId. The module names algorithms by OID, as x509 and cms do; Java's
names (`AES`, `HmacSHA256`) are the same algorithms.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the bag's place, below [secret_count](secret_count.md) |

## Return value

The dotted OID.

## Complexity

Constant.

## Exceptions

`std::out_of_range` for `i` at or past [secret_count](secret_count.md).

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

- [secret_entry](../pkcs12-secret_entry.md): the algorithm of a secret written
- [sgcl::crypto::pkcs12](README.md)
