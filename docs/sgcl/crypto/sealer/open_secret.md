[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::open_secret

```cpp
[[nodiscard]] expected<secret_bytes, error> open_secret(span<const byte> sealed,
                                                        string_view purpose) const;
```

Returns the data of what [seal](seal.md) made, as [open](open.md) does, into a [secret_bytes](../secret_bytes/README.md):
a key, a third party's token, a password kept sealed in a database, opened straight into plain memory zeroed when it
goes, never into managed memory.

## Parameters

| Parameter | Description |
|---|---|
| `sealed` | what [seal](seal.md) made |
| `purpose` | the purpose it was sealed for |

## Return value

The data, or the errors of [open](open.md), [errc::closed](../errc.md) after [close](close.md) among them.

## Complexity

Linear in the size of `sealed`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    crypto::secret_bytes api_key = crypto::random::secret(32);
    auto stored = keys.seal(api_key, "api-key");

    auto back = keys.open_secret(stored, "api-key");
    println("{}", back.value() == api_key);
}
```

Output:

```text
true
```

## See also

- [open](open.md): into a managed vector
- [secret_bytes](../secret_bytes/README.md): where it lands
- [sgcl::crypto::sealer](README.md)
