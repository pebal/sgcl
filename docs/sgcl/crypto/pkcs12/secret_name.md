[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::secret_name

```cpp
string secret_name(size_t i) const;
```

The friendlyName of the `i`-th secret bag: the alias Java's `KeyStore` names the entry by (keytool writes it in lower
case). Empty for a bag without one.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the bag's place, below [secret_count](secret_count.md) |

## Return value

The name.

## Complexity

Linear in the name's length.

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

- [secret](secret.md): a secret by its name
- [sgcl::crypto::pkcs12](README.md)
