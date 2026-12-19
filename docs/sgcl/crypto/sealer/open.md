[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::open

```cpp
[[nodiscard]] expected<vector<byte>, error> open(span<const byte> sealed,
                                                 string_view purpose) const;
```

Returns the data of what [seal](seal.md) made for `purpose` under a key of this set: the key named by the sealed
data's id, the primary or an earlier one. A key id the set does not hold is refused as a wrong tag is, after the same
work: one AEAD open under the primary, whose result is dropped. The plaintext is the user's data, a managed
`vector<byte>`; a secret goes through [open_secret](open_secret.md).

## Parameters

| Parameter | Description |
|---|---|
| `sealed` | what [seal](seal.md) made |
| `purpose` | the purpose it was sealed for |

## Return value

The data, or an [error](../error/README.md): [errc::authentication](../errc.md) when it does not open (another key, another
purpose, changed data), [errc::malformed](../errc.md) when it is shorter than 45 bytes or of another version,
[errc::closed](../errc.md) after [close](close.md).

## Complexity

Linear in the size of `sealed`, and a scan of at most 1024 key ids.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    auto sealed = keys.seal(string("user=42").as_span(), "session");
    println("{}", string(keys.open(sealed, "session").value()));
    println("{}", keys.open(sealed, "invite").error().message());
    println("{}", crypto::sealer::generate().open(sealed, "session").error().message());
    println("{}", keys.open(string("short").as_span(), "session").error().message());
}
```

Output:

```text
user=42
sgcl::crypto::sealer::open: the data does not open (another key, purpose or data)
sgcl::crypto::sealer::open: the data does not open (another key, purpose or data)
sgcl::crypto::sealer::open: not sealed data of this version
```

## See also

- [seal](seal.md): the reverse
- [open_secret](open_secret.md): into a `secret_bytes`
- [sgcl::crypto::sealer](README.md)
