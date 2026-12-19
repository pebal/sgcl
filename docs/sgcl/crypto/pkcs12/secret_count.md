[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::secret_count

```cpp
size_t secret_count() const noexcept;
```

The number of the file's secret bags: Java's `SecretKeyEntry` (AES and HMAC keys), and secret bags of other types,
in the file's order (nested SafeContents read where they stand). [secret_name](secret_name.md),
[secret_algorithm](secret_algorithm.md) and [secret](secret.md) read each by its place.

## Parameters

None.

## Return value

The number; 0 for a file of a key and certificates alone.

## Complexity

Constant.

## Exceptions

None.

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

- [secret](secret.md), [secret_name](secret_name.md), [secret_algorithm](secret_algorithm.md)
- [sgcl::crypto::pkcs12](README.md)
