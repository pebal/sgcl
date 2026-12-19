[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::seal

```cpp
vector<byte> seal(span<const byte> data, string_view purpose) const;
```

Returns `data` sealed under the primary key for `purpose`: `1 ‖ id (4) ‖ nonce (24) ‖ ciphertext ‖ tag (16)`, 45 bytes
more than the data, XChaCha20-Poly1305 with a random nonce of 192 bits and the purpose in the additional data. The
nonce needs no state: random nonces of that length do not collide, whatever the number of messages under a key. Only
this set, or one that holds this key, opens it, and only for the same purpose: a cookie, a field of a database, a job
in a queue.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the data, bytes (a text through `as_span()`) |
| `purpose` | what the data is for: `"session"`, `"invite"`; bound into the seal |

## Return value

The sealed data.

## Complexity

Linear in the size of `data`.

## Exceptions

`logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    auto sealed = keys.seal(string("user=42").as_span(), "session");
    println("{} bytes", sealed.size());
    println("{}", keys.seal(string("user=42").as_span(), "session") == sealed);
}
```

Output:

```text
52 bytes
false
```

## See also

- [open](open.md): the reverse
- [seal_token](seal_token.md): the same as text for a URL, with an expiry
- [sgcl::crypto::sealer](README.md)
