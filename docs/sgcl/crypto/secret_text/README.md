[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::secret_text

```cpp
#include <sgcl/crypto/secret.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class secret_text;
}
```

`sgcl::crypto::secret_text` is text that is a secret — a password, a passphrase, a token, an API secret, a seed
written as text — in the storage of [secret_bytes](../secret_bytes/README.md): up to 64 bytes in the object itself,
past them a block of plain memory zeroed before it is freed and when it grows. It is what a password typed on the
terminal comes back as ([read_password](../read_password.md)), the form a password or a token takes in an options
struct, which copies it with itself, and what the module's key texts come back as: a private key's PEM
([to_pem](../mixin/private_key/to_pem.md)), a JWK's ([jose::jwk::to_pem](../jose-jwk/to_pem.md),
[to_private_json](../jose-jwk/to_private_json.md)), an OpenPGP key armored in the clear
([to_armor](../openpgp-secret_key/to_armor.md)) and an age identity's line
([to_secret_text](../age-identity/to_secret_text.md)). It is the module's rule that a secret lives only in a form that
zeroes its bytes when it lets go of them; this is the form for a secret that is text, `secret_bytes` the one for a secret that is bytes (a key derived, a
file read), and each is made from the other without a copy.

A `secret_text` is not a [string](../../core/string/README.md): a string shares its characters with every copy and
leaves them in managed memory, which the collector does not zero, and every function of the library that keeps text
— in a field, a container, a key — takes it and copies it. A secret is made from a literal or, by name, from any
text (always a copy), read where it is used through [as_string_view](as_string_view.md), never turned into a string
without a line that says so, and copied only with the struct that holds it, or by name. Go has no such form: a
password there is an immutable string, never cleared. Rust's `secrecy::SecretString` is the shape: its
`expose_secret()` is `as_string_view()`, and its `Clone`, opted into, is [clone](clone.md).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Into a secret is a copy.** A literal or an array of `char` makes one implicitly, read up to its first NUL or its
  end, so a designated initializer and an assignment take a literal: `{.password = "…"}`, `o.password = "…"`. Any
  other text — a `string`, a `std::string`, a `string_view`, a `const char*` — makes one only by name,
  `secret_text(text)`. The bytes of a `secret_bytes` are taken over without a copy, `secret_text(std::move(bytes))`.
- **Read where it is used.** [as_string_view](as_string_view.md) gives a view of the object's own bytes, which lives
  as long as the object and dies at [clear](clear.md): the form the library reads text in, a `string_view`
  parameter, never a field, a capture or a value kept. [bytes](bytes.md) gives the `secret_bytes` for a function
  that takes a secret's bytes (`argon2`, `pbkdf2`, `hkdf`, an HMAC's key), [as_span](as_span.md) the same bytes as a
  span.
- **Never a string.** It declares no family: `string s = secret;`, `string_slice(secret)` and the library's
  form for text it keeps (`const req::declares<family::text> auto&`) do not compile, since a declaration of
  `family::text` would let every function that keeps text copy the secret into a string nobody zeroes. A string is
  made of it only by a line that says so, `string(s.as_string_view())`, and what that string holds is the program's.
- **The explicit copy.** The copy constructor is `explicit`: a struct, an `optional`, a `vector` or a class with a
  defaulted copy that holds a secret copies it when it is copied (an aggregate's implicit copy direct-initializes its
  members), each copy in storage of its own, zeroed when it goes — so an options struct holding a password stays
  copyable. The object alone is copied by name, [clone](clone.md), `secret_text(s)` or an assignment, and never by
  passing it: `secret_text b = a;`, an lvalue passed by value and `return s;` of a reference do not compile. A
  temporary, a moved one and `clone()` pass by value. A move leaves the source empty, its bytes zeroed; a moved-from
  secret is an empty one, and every method works on it.
- **Its text.** Everywhere a text is made of it — `txt::format`, `print`, a log's attribute under any key
  ([slog::options](../../slog/options.md)), a mapper's text — it is `[REDACTED]`, whatever the field asks, as
  `secret_bytes` and `secret<N>` are; its bytes are never read for it ([format_value](format_value.md)).
- **Compared in constant time, never hashed or ordered.** `==` and [equals](equals.md) read every byte of both texts
  when the lengths are equal; the lengths are not secret. There is no `<=>`, no `std::hash` and no `sgcl::hash`: a
  secret keys no map — what keys one is derived from it under a random key, never the secret itself.
- **Where it lives.** On the stack, in a `unique_ptr` or as a field of an options struct, its bytes are gone when its
  scope ends. Inside a managed object its inline bytes lie in managed memory until the collector destroys the
  object, so a holder that outlives the use — a state, a connection — calls [clear](clear.md) when its work ends (a
  `close()`, the end, an error), not in a destructor the collector runs later.

## How it works

The object is one `secret_bytes`, 88 bytes, so a field of it costs an options struct 80 bytes more than a `string`
does. Up to 64 bytes of text lie in the object itself: a secret of that length made from a literal, a view or a
string copies the text once, in one pass, and allocates nothing. Past 64 bytes the text lies in one block of plain
memory (`::operator new`) of exactly its length, zeroed before it is freed; `clone()` and the copy make one more
block; `clear()` zeroes the block and frees it at once, and zeroes the inline bytes, so after it nothing of the text
remains anywhere the object wrote. A move passes the block on, or copies the inline bytes and zeroes them in the
source; the destructor zeroes what the object held with stores the compiler cannot drop
([secure_zero](../secure_zero.md)). Making one costs the copy of its text, the zeroing when it goes and, past 64
bytes, that one allocation: measured on Apple silicon with the secret read after it is made, about 5.5 ns for 16
bytes of text, 9 ns for 64, 19 ns for 128 and 48 ns for a kilobyte, from a literal and from a view alike. A
`secret_bytes` of the same length filled by hand, `secret_bytes(n)` and a copy, costs about 3.7 ns for 16 bytes and
5 ns for 64 when the compiler knows the length, 20 ns for 128 and 57 ns for a kilobyte (it zeroes the bytes the
copy then overwrites; the secret writes them once). A comparison reads every byte of both when the lengths are equal, as
`secret_bytes` compares, about 80 ns for a kilobyte. The redaction writes ten bytes and reads nothing of the secret.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `inline_capacity` | `64` | the bytes held in the object itself, with no allocation, `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](secret_text.md) | constructs an empty secret, copies a literal or a text named, takes the bytes of a `secret_bytes` over; the copy is explicit |
| `(destructor)` | zeroes the bytes and frees their block |
| [operator=](operator_assign.md) | takes the text of another secret over, or copies it |
| [clone](clone.md) | a second secret of the same text |

#### Element access

| Function | Description |
|---|---|
| [as_string_view](as_string_view.md) | the text, as a view over the object's own bytes |
| [as_span](as_span.md) | the bytes, as a span over the object's own memory |
| [bytes](bytes.md) | the `secret_bytes` the text lies in |
| [into_bytes](into_bytes.md) | the `secret_bytes` handed over, the secret left empty |

#### Capacity

| Function | Description |
|---|---|
| [size](size.md) | the number of bytes |
| [empty](empty.md) | checks whether there is no text |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | zeroes the text and frees its block |

#### Operations

| Function | Description |
|---|---|
| [equals](equals.md) | compares the secret with a text in constant time |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two secrets in constant time |
| [format_value](format_value.md) | writes `[REDACTED]` for [txt::format](../../txt/format.md) and `println`, whatever the field |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

struct options {
    string user;
    crypto::secret_text password;
    int retries = 0;
};

int main() {
    options o{.user = "alice", .password = "correct horse battery staple"};
    options copy = o;  // the struct copies the secret with itself, into storage of its own
    println("{} {}", copy.password == o.password,
            copy.password.as_span().data() != o.password.as_span().data());
    println("{} {}", o.user, o.password);
    println("{}", o.password.equals("correct horse battery staple"));

    // the bytes go to a key derivation, read in place
    crypto::secret_bytes key =
        crypto::pbkdf2<crypto::sha256>::derive(o.password.bytes(), string("salt").as_span(), 1000,
                                               32);
    println("{}", key.size());
}
```

Output:

```text
true true
alice [REDACTED]
true
32
```

## See also

- [secret_bytes](../secret_bytes/README.md): a secret that is bytes, the storage of this one
- [secret\<N\>](../secret/README.md): a secret of a length known when the program is compiled
- [read_password](../read_password.md): a password typed on the terminal, as a `secret_text`
- [constant_time](../constant_time/README.md): the comparison of secrets
- [slog::options](../../slog/options.md): the redaction of a log's attributes
