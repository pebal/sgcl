[sgcl](../README.md) › [crypto](README.md) › [age](age.md)

# sgcl::crypto::age::decrypt

```cpp
[[nodiscard]] expected<vector<byte>, error> decrypt(span<const byte> file,
                                                    const identity& id);
```

The plaintext of `file`, binary or armored, for `id`: the stanza of the header that is for the identity unwraps the
file key (the others, and stanzas of types it does not know, are passed over), the header's MAC is checked, then every
chunk's tag. A file encrypted under a passphrase does not decrypt with an identity.

## How it works

The header is read where it lies: a stanza costs an entry of 16 bytes (where its arguments and its body lie),
its arguments split and its body decoded only when the identity tries it, so a header of many stanzas costs a few
bytes a byte of it. The payload is opened chunk by chunk straight into the result, sized from the file's length: the
plaintext is the allocation that grows with the file (an armored file's binary form besides). When a chunk's tag
does not match, the chunks opened before it are zeroed with the result, which is let go of: nothing decrypted is left
behind. A result returned is the program's, and the library zeroes none of it.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file's bytes, binary or armored |
| `id` | the identity |

## Return value

The plaintext, or an [error](error/README.md): [errc::authentication](errc.md) when no stanza is the identity's, the
header's MAC or a chunk's tag does not match, or the file is cut short or extended; [errc::malformed](errc.md) when the
header or the armor cannot be read, and for a header past a mebibyte.

## Complexity

Linear in `file.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    auto other = crypto::age::identity::generate();
    auto file = crypto::age::encrypt(string("not for you").as_span(), id.to_recipient());
    println("{}", crypto::age::decrypt(file, other).error().message());
    auto garbage = crypto::age::decrypt(string("not an age file").as_span(), id);
    println("{}", garbage.error().code() == crypto::errc::malformed);
}
```

Output:

```text
age: no identity matched any of the file's recipients
true
```

## See also

- [encrypt](age-encrypt.md): the other way
- [reader](age-reader/README.md): a stream of any size
- [sgcl::crypto::age](age.md)
