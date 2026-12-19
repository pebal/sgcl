[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::text

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    struct text;  // the class gives its characters, UTF-8: as_string() or as_slice(); implies bytes
}
```

The family of the texts of the library: a class whose object gives its characters, UTF-8 in `char`, as a
[string](../string/README.md) or as a [slice](../slice/README.md) with their owner. Its members are `string`, a
text slice (`string_slice`), the documents of encoding, which declare it by implication, and
every class of the program that declares it, and it is what
a function that keeps text asks for, `const req::declares<family::text> auto&`, beside a
[string_view](../aliases.md) for every other text ([the families](README.md)). A class declares it in one line,
`using families = sgcl::families<family::text>;`, and gives at least one of the two forms of the contract; the
provider, [mixin::text](../mixin/text/README.md), derives the other and the read side of a string.

The family is the library's text, UTF-8 in `char`: the wide strings (`u8string`, `u16string`, `u32string`,
`wstring`) and the wide slices are no members — each declares `contiguous<CharT>` of its units and keeps the
provider's read side and comparisons among its own kind — and `string_view`, the standard's view under the library's
name, declares nothing: it is text that is read, not an object that gives text. The family is static: a function
over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<family::text> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `as_string()` | `string as_string() const` | the characters as a `string`: the object's own text as a string value — a string itself (one word, the same object), a slice of the whole of a string the same object, otherwise a string built of the characters | one of the two forms; the class's own, or derived by the provider | a string's: constant; a string built: linear in the characters, one allocation |
| `as_slice()` | `string_slice as_slice() const` (a `slice<char>` is taken too) | the characters as a slice with their owner: a piece of the string or the buffer the object keeps, valid while the slice lives, wherever it goes | one of the two forms; the class's own, or derived by the provider (then the constructor of a slice from the member is explicit: the string it builds is spelled at the call, `string_slice(t)`) | constant where the object keeps its characters in a string or a slice; a string built, held by the slice, where it does not |
| `as_string_view()` | `string_view as_string_view() const` | a view of the characters, which live as long as the object does | optional: only where the characters outlive the call (a string, a slice, a buffer of the object's), never over a text built per call | constant |
| `is_string()` | `bool is_string() const` | whether the object's text is a string value of its own, not the text of a value of another kind | optional: the provider answers `true`; a document node answers by its kind while its `as_string()` converts every kind | constant |

At least one of `as_string()` and `as_slice()` is the class's own; where the class has one, the provider derives the
other. The contract asks for no `noexcept`: a member's method is `noexcept` where it can be, and the provider's
methods, the constructor of a `string` and the constructor of a `slice` from the member are `noexcept` exactly where
the method they call is.

## Implications

`text` implies [bytes](bytes.md): a text's characters are its bytes, with the owner kept, and never the reverse — a
`string` is bytes, a `vector<byte>` is no text. A class that declares `text` therefore lists `bytes` by implication,
and is a member of `bytes` when it meets its contract, an `as_span()` of bytes that live as long as the object: the
provider gives one where the characters are stable (`as_string_view()`, or an own `as_slice()`). A text built on
each call — `as_string()` alone, the characters in a string made for the call — lists `bytes` and does not meet the
contract, since no span of it could outlive the call: `req::declares<T, family::bytes>` is false for it, a function
over `family::bytes` refuses it, and `slice<const byte>(t)` does not compile. Its bytes are reached through its
text: `string(t)` or `string_slice(t)` holds the string it builds, and converts to a `slice<const byte>` with that
string as the owner.

## Provider

[mixin::text\<D\>](../mixin/text/README.md) is the provider: a member derives it for the shared code and keeps the
line that declares the family. It reads the class's text in one order — `as_string_view()` where the class has it
(no copy per read), else the class's own `as_slice()` (a slice copy per read: three words and the owner's barrier),
else the string the class builds with its own `as_string()` (one call per read, whatever it costs) — and gives, over
the contract:

- the form of the contract the class lacks: `as_string()` of an own slice that is the whole of a string, the same
  object, else a copy of the characters, one allocation; `as_slice()` of an own string, the string's object
  shared, constant; of a view, a new string of the characters on every call, which the slice holds — and since a
  derived `as_slice()` may build a string, the constructor of a slice from such a member is explicit
  ([slice](../slice/slice.md)): `string_slice(t)`, never `string_slice s = t`;
- `is_string()`, `true`;
- `as_span()` (the contract of `bytes`), `as_string_view()`, the conversion to `string_view` and `at()`, over stable
  characters only: a text built per call has none of them, since what they return would dangle;
- the read side of `std::string_view` — `length`, `str`, `copy`, `compare`, `starts_with`, `ends_with`,
  `contains`, `find`, `rfind`, the four `find_…_of`, `runes`, `rune_count`, `decode`, `is_valid_utf8`,
  `equal_fold` — on every member, over the text held for the call;
- the comparisons as hidden friends: two objects of the class, the class against any other member of the family
  (`string == name`, `name == string_slice`, either way), against a `string_view`, a literal, a pointer and a
  `std::string`.

The provider looks at no other family. A class that declares the family and gives only the contract, without
the provider, is a full member: a function over the family calls the contract's members and makes a `string` or
a `string_slice` of it; what it lacks is the read side.

## Value

None. The family is static: a function over it takes the full class, and what it keeps past the call is a
[string](../string/README.md) or a text slice of the member, which holds the member's owner, never an erased
object (DESIGN 786).

## The form of a function

- A function that keeps text takes the family and the view, the pair of RULES "Text in":
  `const req::declares<family::text> auto&` for every member, as it is, and `string_view` for every other text
  (a literal, a pointer, a `std::string`, a `std::string_view`), copied into a `string` on entry. In its body it
  makes a [string](../string/string.md) of the member — a string's own object, a slice of the whole of a string
  the same object, otherwise a string of what the member gives — or a [string_slice](../slice/slice.md) of it,
  the member's slice with its owner (a text built per call: a slice of the string it builds), and calls the
  contract's and the provider's methods by name; the class's own method is the one that runs.
- A function that only reads text, and whose result points into nothing of it, takes `string_view` alone; a
  string and every member with stable characters convert to it.
- A test checks membership with `static_assert(req::declares<T, family::text>)`, and its negation for a type
  outside the family (`string_view`, `std::string`, a class with the methods and no line).

## A class of the program

A class joins by the line and one form of the contract, and derives `mixin::text<D>` where it wants the read side; a
class that keeps its characters in a `string` or a `slice` gives `as_slice()` (and the provider's `as_string()`
costs nothing for the whole of a string), one with characters in memory of its own gives `as_string_view()` beside,
and one that builds its text gives `as_string()` alone. A type the program cannot change joins through one
specialization of `family_traits`, which lists the family
(`template<> struct sgcl::family_traits<Vendor> { using families = sgcl::families<family::text>; };`), and gives the
contract's members under the contract's names. The provider's constructor checks, where the class is complete, that
the class gives at least one of `as_string()`, `as_slice()` and `as_string_view()`, and names the three in its
message when it gives none.

## Satisfied by

- [string](../string/README.md): `as_string()` itself, `as_slice()` its object, `as_string_view()`; and so
  `bytes` and `contiguous<char>`;
- a text [slice](../slice/README.md), `string_slice`: `as_slice()` itself,
  `as_string_view()`; and so `bytes`, `contiguous<char>`, `ordered<char>`, `elements<char>`;
- the values of a tree format, [json](../../encoding/json/README.md), [toml](../../encoding/toml/README.md),
  [yaml](../../encoding/yaml/README.md), [cbor](../../encoding/cbor/README.md) and
  [plist](../../encoding/plist/README.md), by the implication of
  [encoding::family::document](../../encoding/family/document.md): `as_string()` alone, the text of a value of any
  kind built for a number or a collection, and so no member of `bytes`; they do not derive the provider;
- a class of the program's that lists the family and gives one of the forms, with or without the provider; a
  type declared through `family_traits`.

Not by `string_view`, `std::string`, `std::string_view`, a literal or a pointer, which declare nothing (they
reach a function through its `string_view` overload); nor by the wide strings and slices (`u16string`,
`slice<const char32_t>`), which are `contiguous<CharT>` of their units; nor by `slice<char>`, a buffer of
characters to write into, nor `vector<char>`; nor by a class with `as_string()` and no line.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>

using namespace sgcl;

// Keeps a text: a member of the family as it is (a string's object shared,
// a slice's or a class's characters copied once), or a view of any other
// text, copied
class label {
public:
    explicit label(const req::declares<family::text> auto& t) : _text(t) {}
    explicit label(string_view t) : _text(t) {}
    const string& text() const noexcept { return _text; }

private:
    string _text;
};

// The program's own text: characters in a buffer of its own, declared by
// the line and given as a view; the provider gives the read side
class name
: public mixin::text<name> {
public:
    using families = sgcl::families<family::text>;

    explicit name(string_view s) { s.copy(_chars, sizeof _chars - 1); }
    string_view as_string_view() const noexcept { return _chars; }

private:
    char _chars[16] = {};
};

int main() {
    string s = "key = value";
    name host("example.com");
    label a(s), b(s.as_slice(6)), c(host), d("literal"), e(std::string("std"));
    println("{} {} {} {} {}", a.text().object() == s.object(), b.text(), c.text(), d.text(),
            e.text());
    println("{} {} {}", host.starts_with("example"), host == "example.com", host.as_slice());
    println("{} {} {}", req::declares<string, family::text>, req::declares<string_slice, family::text>,
            req::declares<name, family::text>);
    println("{} {} {}", req::declares<string_view, family::text>,
            req::declares<std::string, family::text>, req::declares<u32string, family::text>);
}
```

Output:

```text
true value example.com literal std
true true example.com
true true true
false false false
```

A text built on each call lists `bytes` by implication and is no member of it; one whose characters are stable
is, and its bytes are its characters':

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// as_string() alone: the text is built on each call, so nothing of it
// outlives a call
class counter
: public mixin::text<counter> {
public:
    using families = sgcl::families<family::text>;

    explicit counter(int n) : _n(n) {}
    string as_string() const { return to_string(_n); }

private:
    int _n;
};

// as_slice() alone: a piece of a string the object keeps; its characters
// are stable, so the provider gives as_span() and the class is bytes too
class kept
: public mixin::text<kept> {
public:
    using families = sgcl::families<family::text>;

    explicit kept(string_slice piece) : _piece(piece) {}
    string_slice as_slice() const noexcept { return _piece; }

private:
    string_slice _piece;
};

size_t count_bytes(const req::declares<family::bytes> auto& b) {
    return b.as_span().size();
}

int main() {
    counter c(42);
    string s = "hello world";
    kept k(s.as_slice(6));
    println("{} {}", req::declares<counter, family::bytes>, req::declares<kept, family::bytes>);
    println("{} {} {}", count_bytes(s), count_bytes(k), count_bytes(s.as_slice(6)));
    string_slice built(c);  // a slice of the string the counter builds, held by the slice; spelled
    slice<const byte> bytes = string(c);  // the bytes through the text, the string held
    println("{} {} {} {}", built, built.owner() != nullptr, bytes.size(), c.length());
    println("{} {}", k.as_string(), k.as_string().object() == s.object());
    println("{}", kept(s.as_slice()).as_string().object() == s.object());
}
```

Output:

```text
false true
11 5 5
42 true 2 2
world false
true
```

## See also

- [The families](README.md)
- [mixin::text](../mixin/text/README.md): the provider, what it derives and at what cost
- [bytes](bytes.md): what it implies; [elements](elements.md): the third data family
- [string](../string/README.md), [slice](../slice/README.md): the members of the library; [string_view](../aliases.md):
  the view every other text is passed as
- [req::declares](../req/declares.md)
