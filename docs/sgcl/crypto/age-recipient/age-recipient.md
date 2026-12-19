[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [recipient](README.md)

# sgcl::crypto::age::recipient::recipient

```cpp
explicit recipient(string_view text);                                              // (1)
template<size_t N>
explicit recipient(const char (&text)[N]);                                         // (2)
template<class K>
explicit recipient(const K& key) noexcept(std::same_as<K, x25519::public_key>);    // (3)
recipient(std::nullptr_t) = delete;                                                // (4)
```

1. A recipient of its text: `age1…`, or an OpenSSH line `ssh-ed25519 AAAA… comment` or `ssh-rsa AAAA… comment`, as
   [parse](parse.md) reads it. The text is given as a [string_view](../../core/aliases.md), which every text converts
   to: a string or a piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL.
2. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (1), so an
   array never decays to a pointer read to its NUL.
3. A recipient of a public key of the module, a [family::public_key](../family/public_key.md) of a kind age encrypts to: an
   X25519 key (`age1…`); an Ed25519 key as ssh-ed25519, its stanzas going to the key's X25519 form, tagged with its
   wire encoding's digest; an RSA key as ssh-rsa. It takes part only when `K` is one of these three kinds, which it
   asks before the family: a key of another kind, X448, ML-KEM or a public key of the program's own among them, does
   not compile.
   `noexcept` for an X25519 key.
4. Deleted: `age::recipient(nullptr)` does not compile, nor does `age::recipient(0)`, which would otherwise reach the
   text's view.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the recipient's text |
| `key` | a key of the module |

## Complexity

Constant; (1–2) linear in the text.

## Exceptions

- (1–2) `invalid_argument` with [parse](parse.md)'s error's message when the text is not a recipient.
- (3) `invalid_argument` for an RSA key of fewer than 2048 bits.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <concepts>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    crypto::age::recipient r(key.public_key());
    println("{}", r.to_string().starts_with("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5"));
    println("{}", std::constructible_from<crypto::age::recipient, crypto::x448::public_key>);
    try {
        crypto::age::recipient wrong("age1notakey");
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true
false
sgcl::crypto::age::recipient: age: not an X25519 recipient (age1…)
```

## See also

- [parse](parse.md): the same into an `expected`
- [sgcl::crypto::age::recipient](README.md)
