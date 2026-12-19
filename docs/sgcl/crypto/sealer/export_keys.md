[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::export_keys

```cpp
string export_keys(span<const byte> wrapping_key) const;
```

Returns the set as JSON text, every key sealed under `wrapping_key`, 32 bytes from the system's keyring or a KMS:
`{"v":1,"primary":id,"keys":[{"id":…,"created":…,"sealed":"…"}]}`, the primary first, `created` in Unix
milliseconds, each key sealed with XChaCha20-Poly1305 under a key derived from the wrapping key by HKDF-SHA256, its
id in the additional data. The text holds no key in the clear: it may lie in a file or a configuration store beside
the program; [import_keys](import_keys.md) reads it back.

## Parameters

| Parameter | Description |
|---|---|
| `wrapping_key` | the key that seals the keys, 32 bytes |

## Return value

The text.

## Complexity

Linear in the keys.

## Exceptions

- `invalid_argument` when `wrapping_key` is not 32 bytes long.
- `logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes wrapping_key = crypto::random::secret(32);
    auto keys = crypto::sealer::generate().rotate();
    string text = keys.export_keys(wrapping_key);
    println("{}", text.starts_with("{\"v\":1,\"primary\":"));

    auto back = crypto::sealer::import_keys(text, wrapping_key);
    println("{} {}", back->keys().size(), back->keys()[0].id == keys.keys()[0].id);
}
```

Output:

```text
true
2 true
```

## See also

- [import_keys](import_keys.md): the reverse
- [to_keyring](to_keyring.md): the set in the system's keyring instead
- [sgcl::crypto::sealer](README.md)
