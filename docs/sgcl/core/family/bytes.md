[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::bytes

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    struct bytes;  // the class gives its bytes, living as long as it does: as_span(); as_slice() optional
}
```

The family of the objects that give their bytes: the data a program writes, hashes, compresses or encrypts, as it
lies. Its members are the buffers of bytes of the library — a [slice](../slice/README.md) of `const byte`,
`vector<byte>`, `array<byte, N>`, `dynamic_array<byte>`, `inplace_vector<byte, N>` — every text, since
[text](text.md) implies it (a `string` and a text slice give their characters' bytes), and every class of the
program that declares it. It is what a function that keeps bytes asks for,
`const req::declares<family::bytes> auto&`, beside a [span](../aliases.md)`<const byte>` for bytes from anywhere
else ([the families](README.md)).

The contract is a view: `as_span()`, a `span<const byte>` of bytes that live as long as the object. A span holds
nothing, so the family has no cost of its own; what keeps the bytes past the call is a `slice<const byte>` made of
the member, with the owner the member has. The family is static: a function over it takes the full class and calls
its operations through its own type.

## Contract

What a function over `const req::declares<family::bytes> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `as_span()` | `span<const byte> as_span() const` | the bytes of the object as a `std::span` under the library's name: a view that lives as long as the object does, never a copy | required | constant |
| `as_slice()` | `slice<const byte> as_slice() const` | the bytes with their owner, the managed object they lie in, valid while the slice lives | optional: where the class has it, `slice<const byte>(x)` is this slice, implicit; where it has none, the span is copied into a buffer of the slice's own, and the constructor is explicit: the copy is spelled at the call | constant |

The contract asks for no `noexcept`; every member of the library's is `noexcept`.

## Implications

`bytes` implies nothing: bytes are not text (a `vector<byte>` is no `string`), and a buffer of bytes is not a range
of elements by this family alone (`vector<byte>` lists `elements<byte>` itself). It is implied by [text](text.md): a
text's bytes are its characters', with the owner kept, so every member of `text` with stable characters is a member
of `bytes`, and a text built on each call lists `bytes` without meeting the contract ([text](text.md)).

## Provider

None. What its members share is their memory, and a `span` reads it. The provider of `text`,
[mixin::text](../mixin/text/README.md), gives a text its `as_span()` over stable characters. What the library builds
on the contract:

- `slice<const byte>(b)` ([constructor](../slice/slice.md)): the member's `as_slice()` where it has one — a
  vector's and a `dynamic_array`'s buffer, a string's object, a slice's owner carried over — implicit, so such a
  member passes where a `const slice<const byte>&` is taken; and, for a member without `as_slice()`, its
  `as_span()` copied into a managed buffer of the slice's own, linear in the bytes, one allocation, explicit, so
  the copy is spelled at the call: an `array<byte, N>` and an `inplace_vector<byte, N>`, whose bytes lie inside
  the object, are copied so, `slice<const byte>(a)`, and so is a class of the program's that gives `as_span()`
  alone;
- `string(b)` ([constructor](../string/string.md)): the bytes taken for the characters of a new string, explicit,
  for a member that is not a text (`string text(opened)`); a text has the implicit constructor of its own family.

## Value

None. The family is static: a function over it takes the full class, and what it keeps past the call is a
`slice<const byte>` of the member, which holds the member's owner, never an erased object (DESIGN 786).

## The form of a function

- A function that keeps bytes takes the family and the span: `const req::declares<family::bytes> auto&` for every
  member, which it keeps as `slice<const byte>(b)` with the owner the member has, and `span<const byte>` for bytes
  from anywhere else (a `std::vector<byte>`, a `std::array`, a stack buffer), which it copies into a
  `vector<byte>` of its own. A span is never a field, a member of a kept value or a capture of a deferred
  call, and what goes to another thread is a slice ([the rules](../README.md#the-rules)).
- A function that only reads bytes takes `span<const byte>` alone: `std::span`'s range constructor takes every
  contiguous container of bytes, the library's and the standard's, as it is; a text gives its bytes by
  `as_span()`.
- A test checks membership with `static_assert(req::declares<T, family::bytes>)`, and its negation for a type
  outside the family (`std::vector<byte>`, `slice<byte>`, a text built per call).

## A class of the program

A class joins by the line, `using families = sgcl::families<family::bytes>;`, and `as_span()` over bytes that live
as long as the object; a class whose bytes lie in a managed buffer of its own (a `vector<byte>` member) gives
`as_slice()` too, so that a slice made of it shares the buffer instead of copying. A type the program cannot change
joins through one specialization of `family_traits`, and gives `as_span()` under that name.

## Satisfied by

- `slice<const byte>`: `as_span()` and `as_slice()` itself;
- `vector<byte>`, `dynamic_array<byte>`: `as_span()` over the elements, `as_slice()` with the buffer as the owner;
- `array<byte, N>` (and `array<byte, 0>`), `inplace_vector<byte, N>`: `as_span()` over the bytes inside the object,
  no `as_slice()` (a slice made of them copies the bytes, and is spelled: `slice<const byte>(a)`);
- [string](../string/README.md) and a text [slice](../slice/README.md), through `text`: `as_span()` of the
  characters' bytes, `as_slice()` their characters (a byte slice is made of them with the owner carried over);
- a class of the program's with the line and `as_span()`; a text class whose characters are stable.

Not by `slice<byte>`, a buffer to write into, nor `vector<char>` or `vector<unsigned char>`, whose elements are not
`byte`; nor by `std::vector<byte>`, `std::array<byte, N>` or `span<const byte>` itself, which declare nothing (they
reach a function through its `span` overload); nor by a text built on each call ([text](text.md)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

// Reads bytes: a span, which every contiguous memory of bytes converts to
size_t count_zero(span<const byte> bytes) {
    size_t n = 0;
    for (byte b : bytes) {
        n += b == byte{0};
    }
    return n;
}

// Keeps bytes: a member of the family with the owner it has, or any other
// bytes through a span, copied
struct message {
    slice<const byte> payload;

    explicit message(const req::declares<family::bytes> auto& b) : payload(b) {}
    explicit message(span<const byte> b) : payload(vector<byte>(b.begin(), b.end())) {}
};

int main() {
    vector<byte> buffer = {byte{1}, byte{0}, byte{0}};
    std::vector<byte> plain = {byte{0}, byte{2}};
    string text = "ab";
    println("{} {} {}", count_zero(buffer), count_zero(plain), count_zero(text.as_span()));

    message a(buffer), b(text), c(plain), d(text.as_slice(1));
    println("{} {} {} {}", a.payload.owner() == buffer.as_slice().owner(),
            b.payload.owner().get() == text.object(), c.payload.owner() != nullptr, d.payload.size());
    println("{} {} {}", req::declares<vector<byte>, family::bytes>, req::declares<string, family::bytes>,
            req::declares<std::vector<byte>, family::bytes>);
    println("{} {}", req::declares<slice<byte>, family::bytes>, req::declares<vector<char>, family::bytes>);
}
```

Output:

```text
2 1 0
true true true 1
true true false
false false
```

A class of the program with `as_span()` alone: a slice made of it copies the bytes, the copy spelled at the call,
and a string made of it takes them for characters:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// The program's own bytes: a fixed buffer, the line and the contract
class tag {
public:
    using families = sgcl::families<family::bytes>;

    span<const byte> as_span() const noexcept { return _bytes; }

private:
    byte _bytes[2] = {byte{'o'}, byte{'k'}};
};

int main() {
    tag t;
    slice<const byte> kept(t);  // no as_slice(): the span copied into a buffer of its own
    string text(t);  // the bytes taken for characters
    println("{} {} {} {}", kept.size(), kept.owner() != nullptr, kept.data() != t.as_span().data(), text);
}
```

Output:

```text
2 true true ok
```

## See also

- [The families](README.md)
- [text](text.md): the family that implies it; [elements](elements.md): elements of any type with their owner
- [slice](../slice/README.md): a byte slice made of any member, [string](../string/string.md): a string of bytes
- [span](../aliases.md): the view that reads bytes
- [req::declares](../req/declares.md)
