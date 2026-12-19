[sgcl](../../README.md) › [crypto](../README.md) › [aes_siv](README.md)

# sgcl::crypto::aes_siv::clone

```cpp
aes_siv clone() const;
```

A second object with the same key: a copy of a secret, made on purpose and by name. The two seal and open alike and
are zeroed each on its own. One object serves any number of threads; a clone is for a second owner.

## Parameters

None.

## Return value

An object with the key of this one.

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
    crypto::aes_siv siv(vector<byte>(32));
    crypto::aes_siv copy = siv.clone();
    println("{}", siv.seal({}, string("the same key").as_span()) ==
                      copy.seal({}, string("the same key").as_span()));
}
```

Output:

```text
true
```

## See also

- [(constructor)](aes_siv.md): sets up a key
- [sgcl::crypto::aes_siv](README.md)
