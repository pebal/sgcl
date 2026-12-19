[sgcl](../../README.md) › [crypto](../README.md) › [aes_cmac](README.md)

# sgcl::crypto::aes_cmac::clone

```cpp
aes_cmac clone() const;
```

A second MAC under the same key, at the same point of its message: a branch of the message, asked for by name where
a hasher's copy constructor would make one by accident. The two go on, and are zeroed, each on its own.

## Parameters

None.

## Return value

A MAC with the key and the message so far of this one.

## Complexity

Constant.

## Exceptions

`logic_error` when the object was moved from and holds no key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode("2b7e151628aed2a6abf7158809cf4f3c").value();
    crypto::aes_cmac mac(key);
    mac.update("common prefix, ");
    crypto::aes_cmac other = mac.clone();
    mac.update("one ending");
    other.update("another ending");
    println("{}", mac.value() == other.value());
    println("{}", other.value() ==
                      crypto::aes_cmac::of(string("common prefix, another ending").as_span(), key));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](aes_cmac.md): a MAC under a key
- [sgcl::crypto::aes_cmac](README.md)
