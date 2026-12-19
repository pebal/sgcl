[sgcl](../../README.md) › [crypto](../README.md) › [aes_xts](README.md)

# sgcl::crypto::aes_xts::clone

```cpp
aes_xts clone() const;
```

A second object with the same two keys: a copy of a secret, made on purpose and by name. The two encrypt alike and
are zeroed each on its own. One object serves any number of threads; a clone is for a second owner.

## Parameters

None.

## Return value

An object with the keys of this one.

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
    crypto::aes_xts xts(crypto::random::bytes(32));
    crypto::aes_xts copy = xts.clone();
    vector<byte> sector(512);
    println("{}", xts.encrypt(sector, 7) == copy.encrypt(sector, 7));
}
```

Output:

```text
true
```

## See also

- [(constructor)](aes_xts.md): sets up the keys
- [sgcl::crypto::aes_xts](README.md)
