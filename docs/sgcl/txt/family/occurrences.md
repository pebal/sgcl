[sgcl](../../README.md) › [txt](../README.md) › [family](README.md)

# sgcl::txt::family::occurrences

```cpp
#include <sgcl/txt/family.h>   // or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct occurrences;  // text(), pattern(); implies sgcl::family::enumerable<string_slice>
}
```

The family of the ranges of every occurrence of a pattern in a text: whatever walks the slices of the text the
matches cover, left to right and never overlapping, keeps the text and the pattern, and declares the family in one
line. Its members are [fold_matches and normalized_matches](../fold_matches/README.md) (the matches of a folded or
decomposed pattern) and [collated_matches](../collated_matches/README.md) (the matches by a collator). How a match
is found and where it ends are the member's. The family is static: a function over it takes the full class and calls
its operations through its own type.

## Contract

What a function over `const req::declares<txt::family::occurrences> auto&` may call, beside what the implication
brings.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `text()` | `text() const` | the text searched, a slice of it | required | constant |
| `pattern()` | `pattern() const` | the pattern, prepared: the member's `searcher_type` | required | constant |

`count`, `empty` and an iterator's `pos` and `size`, where a match begins and how many bytes it covers, are each
class's own, not the family's.

## Implications

`occurrences` implies [enumerable\<string_slice\>](../../core/family/enumerable.md): every member is a range
whose elements are slices of the text, `begin()` and `end()` and range-for, and a function over any range of pieces
of a text takes it. The elements' questions (`contains`, `index_of`, `starts_with` and the rest) are core's
[mixin::container_ops](../../core/mixin/container_ops/README.md), which every member derives.

## Provider

None. The walk is the member's, the questions about the elements core's.

## Value

None. Nothing in the library keeps a range whose type it does not know.

## The form of a function

- A function over any range of occurrences takes the full class,
  `const req::declares<txt::family::occurrences> auto& r`, and walks it or calls `r.text()`; the class's own member
  runs, a static call, and nothing is made at the call. A function that needs only the pieces asks for
  `const req::declares<sgcl::family::enumerable<string_slice>> auto&`, and takes the five ranges of
  [segments](segments.md) too.
- A test checks membership with `static_assert(req::declares<T, txt::family::occurrences>)`, and its negation for a
  type outside the family: a [regex_matches](../regex_matches/README.md), a class of the program with the members and
  no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<txt::family::occurrences>;`, `text()`, `pattern()` and
the members of an `enumerable<string_slice>`, whose contract the implication asks too; every function of the
form above takes it then.

## Satisfied by

- [fold_matches, normalized_matches](../fold_matches/README.md), [collated_matches](../collated_matches/README.md);
- a class with the line and the members.

Not by [regex_matches](../regex_matches/README.md), whose elements are matches with their groups and which keeps no
pattern of its own (it declares core's `enumerable<match>` alone); not by a range of pieces
([words](../words/README.md)), nor by a [vector](../../core/vector/README.md) of slices, nor by a class with the same
members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// Any range of occurrences: where each begins, and the text it covers
void where(const req::declares<txt::family::occurrences> auto& matches) {
    for (auto it = matches.begin(); it != matches.end(); ++it) {
        print("{}:{} ", it.pos(), *it);
    }
    println();
}

int main() {
    string text = "Straße, STRASSE, strasse";
    where(txt::fold_matches(text, "strasse"));
    where(txt::collated_matches(txt::collator(txt::strength::primary), text, "strasse"));
    println("{} {}", req::declares<txt::normalized_matches, txt::family::occurrences>,
            req::declares<txt::regex_matches, txt::family::occurrences>);
    println("{}", req::declares<txt::fold_matches, sgcl::family::enumerable<string_slice>>);
}
```

Output:

```text
0:Straße 9:STRASSE 18:strasse 
0:Straße 9:STRASSE 18:strasse 
true false
true
```

## See also

- [The families of txt](README.md)
- [segments](segments.md): the other ranges of pieces of a text
- [prepared_text](prepared_text.md): a text prepared once and asked about many patterns
- [enumerable](../../core/family/enumerable.md): the family of core the ranges imply
- [req::declares](../../core/req/declares.md)
