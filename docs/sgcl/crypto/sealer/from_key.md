[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::from_key

```cpp
static expected<sealer, error> from_key(span<const byte> key);
```

Makes a set of one key of 32 bytes, its primary, its id derived from it: a key the program keeps elsewhere (a KMS, a
secret of its deployment). The same key gives the same id, so what one process seals another opens. Its `created` is
now.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the 32 bytes of the key, a [secret_bytes](../secret_bytes/README.md) or any bytes |

## Return value

The set, or an [error](../error/README.md) [errc::invalid_key](../errc.md) when `key` is not 32 bytes long.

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
    crypto::secret_bytes key = crypto::random::secret(32);
    auto writer = crypto::sealer::from_key(key);
    auto reader = crypto::sealer::from_key(key);
    auto sealed = writer->seal(string("shared").as_span(), "jobs");
    println("{}", string(reader->open(sealed, "jobs").value()));
    println("{}", crypto::sealer::from_key(crypto::random::secret(16)).error().message());
}
```

Output:

```text
shared
sgcl::crypto::sealer: a key is 32 bytes
```

## See also

- [from_keys](from_keys.md): a primary and earlier keys
- [generate](generate.md): a new random key
- [sgcl::crypto::sealer](README.md)
