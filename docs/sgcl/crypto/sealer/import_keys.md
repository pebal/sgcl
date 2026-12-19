[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::import_keys

```cpp
static expected<sealer, error> import_keys(string_view text, span<const byte> wrapping_key);
```

Returns the set of [export_keys](export_keys.md)' text, every key opened under `wrapping_key` and checked to have its
id, the primary first and the others in their order, each with its `created`. The text is read only up to its limits,
1 MiB and 1024 keys, checked before any key is opened.

## Parameters

| Parameter | Description |
|---|---|
| `text` | what [export_keys](export_keys.md) wrote, read where it lies and not kept |
| `wrapping_key` | the key it was sealed under, 32 bytes |

## Return value

The set, or an [error](../error/README.md): [errc::authentication](../errc.md) when a key does not open under the
wrapping key, [errc::malformed](../errc.md) for text that is not what `export_keys` writes (more than 1 MiB, more than
1024 keys, a key under an id that is not its own, two keys of one id, no primary among them),
[errc::invalid_key](../errc.md) for a wrapping key that is not 32 bytes long.

## Complexity

Linear in the size of `text`, and quadratic in the keys, at most 1024: each id is looked for among those before it.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes wrapping_key = crypto::random::secret(32);
    auto keys = crypto::sealer::generate();
    string text = keys.export_keys(wrapping_key);
    auto sealed = keys.seal(string("kept").as_span(), "notes");

    auto back = crypto::sealer::import_keys(text, wrapping_key);
    println("{}", string(back->open(sealed, "notes").value()));
    println("{}", crypto::sealer::import_keys(text, crypto::random::secret(32)).error().message());
}
```

Output:

```text
kept
sgcl::crypto::sealer::import_keys: a key does not open under the wrapping key
```

## See also

- [export_keys](export_keys.md): the reverse
- [from_keyring](from_keyring.md): the set from the system's keyring
- [sgcl::crypto::sealer](README.md)
