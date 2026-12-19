[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::secret_text

```cpp
secret_text() noexcept = default;                           // (1)
template<size_t N>
secret_text(const char (&text)[N]) noexcept;                // (2)
explicit secret_text(string_view text) noexcept;            // (3)
explicit secret_text(secret_bytes&& bytes) noexcept;        // (4)
explicit secret_text(const secret_text& other) noexcept;    // (5)
secret_text(secret_text&&) noexcept = default;              // (6)
template<std::same_as<std::nullptr_t> P>
secret_text(P) = delete;                                    // (7)
```

1. Empty. Nothing is allocated.
2. A literal or an array of `char`: its characters up to its first NUL or its end, copied. Implicit, so a designated
   initializer and an assignment take a literal, `{.password = "…"}`, `o.password = "…"`. A `const char*` is not an
   array: a pointer is taken by (3) alone.
3. Any text, copied: the one way a `string`, a `std::string`, a `string_view` or a `const char*` becomes a secret, by
   name at the site, `secret_text(text)`, never by a conversion the compiler makes.
4. The bytes of a `secret_bytes` taken over, no copy: a block is handed on, inline bytes are copied and zeroed in the
   other, which is left empty. What [read_password](../read_password.md) and [read_secret](../read_secret.md) read, as
   text.
5. The copy, explicit: a struct, an `optional`, a `vector` or a class with a defaulted copy that holds a secret copies
   it with itself, each copy in storage of its own; the secret alone is copied by name, `secret_text(s)` or
   [clone](clone.md), and `secret_text b = a;`, an lvalue passed by value and `return s;` of a reference do not
   compile.
6. Takes the text of the other secret over: a block is handed on, inline bytes are copied and zeroed in the other
   secret, which is left empty.
7. `nullptr` is refused.

The destructor zeroes what the secret held, with stores the compiler cannot drop, and frees its block.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text copied |
| `bytes` | the secret whose bytes are taken over |
| `other` | the secret copied, or taken over |

## Complexity

- (1), (7) Constant.
- (2), (3), (5) Linear in the length of the text.
- (4), (6) Constant; linear in the inline bytes, at most 64.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <string>
#include <type_traits>

using namespace sgcl;

int main() {
    crypto::secret_text none;
    crypto::secret_text literal = "hunter2";
    std::string typed = "hunter2";
    crypto::secret_text named(typed);
    char field[16] = "abc";
    crypto::secret_text from_field(field);
    println("{} {} {} {}", none.empty(), literal == named, literal.size(), from_field.size());

    crypto::secret_text copy(literal);  // by name
    crypto::secret_text moved(std::move(literal));
    println("{} {} {}", copy == moved, literal.empty(), moved.size());

    // the copy is explicit: a copy-initialization does not compile, a direct one does
    println("{}", std::is_convertible_v<const crypto::secret_text&, crypto::secret_text>);
    println("{}", std::is_constructible_v<crypto::secret_text, const crypto::secret_text&>);
}
```

Output:

```text
true true 7 3
true true 7
false
true
```

## See also

- [operator=](operator_assign.md): the move and the copy by an assignment
- [clone](clone.md): a copy by name
- [into_bytes](into_bytes.md): the storage handed over as a `secret_bytes`
- [sgcl::crypto::secret_text](README.md)
