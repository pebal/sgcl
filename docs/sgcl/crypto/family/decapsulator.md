[sgcl](../../README.md) › [crypto](../README.md) › [family](README.md)

# sgcl::crypto::family::decapsulator

```cpp
#include <sgcl/crypto/family.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::family {
    struct decapsulator;  // static generate(), static from_seed(span<const byte>), seed() const,
                          // encapsulation_key() const, decapsulate(span<const byte>) const
}
```

The family of the decapsulation keys of a KEM: whatever is made new or from its seed, gives its seed and the
encapsulation key it publishes, and turns every ciphertext sent to it into the shared key the sender made, and
declares the family in one line. Its members are the decapsulation keys of the three ML-KEM sets,
`mlkem512::decapsulation_key`, [mlkem768::decapsulation_key](../mlkem768-decapsulation_key/README.md) and
`mlkem1024::decapsulation_key`. It is Go's `crypto.Decapsulator`, asked for statically. The family is static: a
function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<crypto::family::decapsulator> auto&` may call, and the static forms a
function calls on the class.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `generate()` | `static generate()`, exactly the class | a new key from [random](../random/README.md) | required | one key generation |
| `from_seed(seed)` | `static from_seed(span<const byte>)`, an `expected` | the key of its seed; `errc::invalid_key` for another length | required | one key generation |
| `seed()` | `seed() const` | the seed the key is kept as, a [secret\<N\>](../secret/README.md) in every member | required | constant |
| `encapsulation_key()` | `encapsulation_key() const`, a class | the public half to publish, a member of [encapsulator](encapsulator.md) in every member | required | linear in the key |
| `decapsulate(ciphertext)` | `decapsulate(span<const byte>) const`, an `expected` | the shared key of a ciphertext; `errc::malformed` for one of another length | required | one decapsulation |

The contract asks for no `noexcept`.

`clone` and `==` in constant time are each class's own and outside the contract. A key moved from refuses every
operation with `std::logic_error` until a key is assigned to it.

## Implications

`decapsulator` implies nothing and is implied by nothing. A decapsulation key is no [private_key](private_key.md) of
the family, and [hpke::private_key](../hpke-private_key/README.md), whose KEMs are inside the setup of a recipient,
is no decapsulator.

## Provider

None. The forms of the three sets' keys are written once, in a base of the library's own that holds the seed, the
expanded key and the matrix: the implementation, not a provider, and no name of the public interface.

## Value

None. Nothing in the library keeps a decapsulation key whose set it does not know, and a key is move-only, held
where its secret is safe.

## The form of a function

- A function that decapsulates with a key of any set takes the full class,
  `const req::declares<crypto::family::decapsulator> auto& key`, and calls `key.decapsulate(ciphertext)` and
  `key.encapsulation_key()`: the class's own members run, a static call, and nothing is made at the call. One that
  takes the key over takes it by value, and the caller moves it in.
- A function that makes a key of a set it is given takes the class as a template parameter,
  `template<class K> requires req::declares<K, crypto::family::decapsulator>`, and calls `K::generate()` or
  `K::from_seed(seed)`.
- A test checks membership with `static_assert(req::declares<T, crypto::family::decapsulator>)`, and its negation
  for a type outside the family: an encapsulation key, a private key of the module.

## A class of the program

A class joins by the line, `using families = sgcl::families<crypto::family::decapsulator>;`, and the five members of
the contract's shape; every function of the form above takes it then.

## Satisfied by

- `mlkem512::decapsulation_key`, [mlkem768::decapsulation_key](../mlkem768-decapsulation_key/README.md),
  `mlkem1024::decapsulation_key`;
- a class with the line and the five members.

Not by an encapsulation key (the family [encapsulator](encapsulator.md)), by the private keys of the module, by
[hpke::private_key](../hpke-private_key/README.md), nor by a class with `decapsulate` and no line.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any set, given by its class: a key made, kept as its seed, and made again from it
template<class K> requires req::declares<K, crypto::family::decapsulator>
bool kept_as_seed() {
    K key = K::generate();
    auto again = K::from_seed(key.seed());
    auto sent = key.encapsulation_key().encapsulate();
    return again && again->decapsulate(sent.ciphertext) == sent.shared_key;
}

int main() {
    println("{} {}", kept_as_seed<crypto::mlkem512::decapsulation_key>(),
            kept_as_seed<crypto::mlkem1024::decapsulation_key>());
    println("{} {} {}", req::declares<crypto::mlkem768::decapsulation_key, crypto::family::decapsulator>,
            req::declares<crypto::mlkem768::encapsulation_key, crypto::family::decapsulator>,
            req::declares<crypto::x25519::private_key, crypto::family::decapsulator>);
}
```

Output:

```text
true true
true false false
```

## See also

- [The families of crypto](README.md)
- [encapsulator](encapsulator.md): the other half
- [mlkem768::decapsulation_key](../mlkem768-decapsulation_key/README.md): the members and their forms
- [ML-KEM](../mlkem.md): the parameter sets, the sizes, the rules
- [req::declares](../../core/req/declares.md)
