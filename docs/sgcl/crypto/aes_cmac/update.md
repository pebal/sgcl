[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::update

```cpp
void update(span<const byte> data) noexcept;
```

Takes the bytes of `data` into the message, after everything taken before: a message fed in pieces of any length
has the tag of the whole. Whole blocks go through the chain at once; the last 1 to 16 bytes wait in the object, since
the last block of the message is XORed with a subkey and is known as the last only when no more come.

The text forms — a `string`, a text slice, a literal, a C string, a `std::string_view` — and a `span<byte>` are the
mixin's ([hash::mixin::hasher](../../hash/mixin/hasher/README.md)).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the message |

## Return value

None.

## Complexity

Linear in `data.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    // RFC 4493, example 3: 40 bytes, fed in two pieces
    vector<byte> message = encoding::hex::decode(
        "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411").value();
    crypto::aes_cmac mac(key);
    mac.update(span<const byte>(message.data(), 21));
    mac.update(span<const byte>(message.data() + 21, 19));
    println(encoding::hex::encode(mac.value()));
}
```

Output:

```text
dfa66747de9ae63030ca32611497c827
```

## See also

- [value](value.md): the tag of what was taken in
- [hash::mixin::hasher](../../hash/mixin/hasher/README.md): the text forms, `copy_from` for a stream
- [sgcl::crypto::aes_cmac](README.md)
