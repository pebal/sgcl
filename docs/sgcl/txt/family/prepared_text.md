[sgcl](../../README.md) › [txt](../README.md) › [family](README.md)

# sgcl::txt::family::prepared_text

```cpp
#include <sgcl/txt/family.h>   // or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct prepared_text;  // contains(pattern) -> bool, find(pattern), text(); all const
}
```

The family of the texts prepared once and asked about many patterns: whatever answers whether a pattern occurs in it
and where, prepared the way the text was, keeps the text it was made from, and declares the family in one line. Its
members are [folded_text and normalized_text](../folded_text/README.md) (the text folded, or decomposed) and
[collated_text](../collated_text/README.md) (the text weighed by a collator). How the text was prepared and what a
match is — an occurrence over code points, a collator's match over elements — are the member's. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<txt::family::prepared_text> auto&` may call, each with a pattern as a
[string_view](../../core/aliases.md), only read (a string, a slice, a literal and a `std::string` convert).

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `contains(pattern)` | `contains(string_view) const`, exactly `bool` | whether the pattern, prepared the way the text was, occurs in it | required; [mixin::prepared_text](../mixin/prepared_text/README.md) gives it over the class's `find` | the pattern prepared, then a walk of the text |
| `find(pattern)` | `find(string_view) const` | the first match, an `optional` of the member's kind of match | required | as `contains` |
| `text()` | `text() const` | the text the object was made from | required | constant |

`contains` and `find` of the class's `searcher_type` (a pattern prepared once), `find` from a position, `count`,
`size`, `empty` and a collated text's `starts_with` and `ends_with` are each class's own, not the family's.

## Implications

`prepared_text` implies nothing and is implied by nothing.

## Provider

[mixin::prepared_text\<D\>](../mixin/prepared_text/README.md) gives [contains](../mixin/prepared_text/contains.md)
of a pattern, as a text or as the class's `searcher_type`, as the class's `find` from the start, found or not.

The provider's constructor checks the class: one without a `find(pattern)` answering an `optional` fails to compile with
"sgcl::txt::mixin::prepared_text: the class gives no find(pattern) answering an optional, which contains(pattern) is
made of (the contract of family::prepared_text)", and one without a `text()` with "sgcl::txt::mixin::prepared_text: the
class gives no text() (the contract of family::prepared_text)".

## Value

None. Nothing in the library keeps a prepared text whose type it does not know.

## The form of a function

- A function over any prepared text takes the full class, `const req::declares<txt::family::prepared_text> auto& t`,
  and calls `t.contains(pattern)`; the class's own member or its provider's runs, a static call, and nothing is made
  at the call. A function that asks many texts about one pattern prepares it once, as the class's `searcher_type`,
  which the contract does not name.
- A test checks membership with `static_assert(req::declares<T, txt::family::prepared_text>)`, and its negation for
  a type outside the family: a [string](../../core/string/README.md), a class of the program with the three members
  and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<txt::family::prepared_text>;`, a `find` and a `text`,
and a `contains`, its own or the provider's over its `find`; every function of the form above takes it then.

## Satisfied by

- [folded_text, normalized_text](../folded_text/README.md), [collated_text](../collated_text/README.md);
- a class with the line and the three members.

Not by a pattern ([fold_searcher](../fold_searcher/README.md), a [matcher](matcher.md)), nor by a range of
occurrences ([fold_matches](../fold_matches/README.md)), nor by a [string](../../core/string/README.md), nor by a
class with the same members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// Any prepared text: how often each name is in it, if at all
void mentions(const req::declares<txt::family::prepared_text> auto& text) {
    for (const char* name : {"Gödel", "Escher", "Bach"}) {
        if (text.contains(name)) {
            print("{} {}  ", name, text.count(name));
        }
    }
    println();
}

int main() {
    string book = "GÖDEL, Escher, Bach: Godel and godel, ESCHER";
    mentions(txt::folded_text(book));
    mentions(txt::collated_text(txt::collator(txt::strength::primary), book));
    println("{} {}", req::declares<txt::normalized_text, txt::family::prepared_text>,
            req::declares<string, txt::family::prepared_text>);
}
```

Output:

```text
Gödel 1  Escher 2  Bach 1  
Gödel 3  Escher 2  Bach 1  
true false
```

## See also

- [The families of txt](README.md)
- [mixin::prepared_text](../mixin/prepared_text/README.md): the provider of `contains`
- [occurrences](occurrences.md): every occurrence of one pattern, as a range
- [matcher](matcher.md): the other side, a pattern prepared once
- [req::declares](../../core/req/declares.md)
