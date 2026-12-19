[sgcl](../../README.md) › [crypto](../README.md) › [aes_ccm](README.md)

# sgcl::crypto::aes_ccm::clone

```cpp
aes_ccm clone() const;
```

A second object with the same key and the same tag's length: a copy of a secret, made on purpose and by name. The two
seal and open alike and are zeroed each on its own. One object serves any number of threads; a clone is for a second
owner.

## Parameters

None.

## Return value

An object with the key and the tag's length of this one.

## Complexity

Constant.

## Exceptions

`logic_error` when the object was moved from and holds no key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::aes_ccm ccm(vector<byte>(16), 8);
    crypto::aes_ccm copy = ccm.clone();
    vector<byte> nonce(13);
    println("{}", ccm.seal(nonce, string("the same key").as_span()) ==
                      copy.seal(nonce, string("the same key").as_span()));
}
```

Output:

```text
true
```

## See also

- [(constructor)](aes_ccm.md): sets up a key
- [sgcl::crypto::aes_ccm](README.md)
