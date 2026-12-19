[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::encapsulator

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct encapsulator;  // static from_bytes(span<const byte>), bytes() const, encapsulate() const
}
```

The family of the encapsulation keys of a KEM: whatever is read from its published bytes, checked, gives them back,
and makes a fresh shared key with the ciphertext that carries it to the owner of the other half, and declares the
family in one line. Its members are the encapsulation keys of the three ML-KEM sets, `mlkem512::encapsulation_key`,
[mlkem768::encapsulation_key](../mlkem768-encapsulation_key/README.md) and `mlkem1024::encapsulation_key`. It is
Go's `crypto.Encapsulator`, asked for statically. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::encapsulator> auto&` may call, and the static form a
function calls on the class.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `from_bytes(bytes)` | `static from_bytes(span<const byte>)`, an `expected` | the key of its published bytes, checked; `errc::invalid_key` for another length or a coefficient out of range | required | linear in the key, the matrix made once |
| `bytes()` | `bytes() const`, exactly `vector<byte>` | the key's bytes, the form it is published in | required | linear in the key |
| `encapsulate()` | `encapsulate() const`, a class | a fresh shared key and the ciphertext to send, the set's own `encapsulation` | required | one encapsulation, from 32 random bytes |

The contract asks for no `noexcept`; every member's three are `noexcept`.

`==`, which compares the bytes of two keys of one set, is each class's own and outside the contract.

## Implications

`encapsulator` implies nothing and is implied by nothing. An encapsulation key is no [public_key](public_key.md) of
the family: a KEM is another shape than a key agreement, and the public key of [HPKE](../hpke-public_key/README.md),
whose KEMs are inside the setup of a sender, is no encapsulator.

## Provider

None. The forms of the three sets' keys are written once, in a base of the library's own that holds the key's bytes
and its matrix: the implementation, not a provider, and no name of the public interface.

## Value

None. Nothing in the library keeps an encapsulation key whose set it does not know.

## The form of a function

- A function that encapsulates to a key of any set takes the full class,
  `const req::declares<crypto::family::encapsulator> auto& key`, and calls `key.encapsulate()`: the class's own
  member runs, a static call, and nothing is made at the call.
- A function that reads a key of a set it is given takes the class as a template parameter,
  `template<class K> requires req::declares<K, crypto::family::encapsulator>`, and calls `K::from_bytes(bytes)`.
- A test checks membership with `static_assert(req::declares<T, crypto::family::encapsulator>)`, and its negation
  for a type outside the family: a decapsulation key, the public key of a key agreement.

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::encapsulator>;`, a static `from_bytes`
giving an `expected`, `bytes()` and `encapsulate()`; every function of the form above takes it then.

## Satisfied by

- `mlkem512::encapsulation_key`, [mlkem768::encapsulation_key](../mlkem768-encapsulation_key/README.md),
  `mlkem1024::encapsulation_key`;
- a class with the line and the three members.

Not by a decapsulation key (the family [decapsulator](decapsulator.md)), by the public keys of the module, by
[hpke::public_key](../hpke-public_key/README.md), nor by a class with `encapsulate` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any encapsulation key: the length of what an encapsulation to it sends
size_t sent_length(const req::declares<crypto::family::encapsulator> auto& key) {
    return key.encapsulate().ciphertext.size();
}

// A key of a set given by its class, read from the bytes its owner published
template<class K> requires req::declares<K, crypto::family::encapsulator>
bool reads(const vector<byte>& published) {
    auto key = K::from_bytes(published);
    return key && key->bytes() == published;
}

int main() {
    auto owner = crypto::mlkem1024::decapsulation_key::generate();
    println("{}", sent_length(owner.encapsulation_key()));
    vector<byte> published = owner.encapsulation_key().bytes();
    println("{} {}", reads<crypto::mlkem1024::encapsulation_key>(published),
            reads<crypto::mlkem768::encapsulation_key>(published));
    println("{} {} {}", req::declares<crypto::mlkem512::encapsulation_key, crypto::family::encapsulator>,
            req::declares<crypto::mlkem512::decapsulation_key, crypto::family::encapsulator>,
            req::declares<crypto::x25519::public_key, crypto::family::encapsulator>);
}
```

Output:

```text
1568
true false
true false false
```

## See also

- [The families of crypto](README.md)
- [decapsulator](decapsulator.md): the other half
- [mlkem768::encapsulation_key](../mlkem768-encapsulation_key/README.md): the members and their forms
- [ML-KEM](../mlkem.md): the parameter sets, the sizes, the rules
- [req::declares](../../core/req/declares.md)
