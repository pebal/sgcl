[sgcl](../../README.md) › [txt](../README.md) › [family](README.md)

# sgcl::txt::family::segments

```cpp
#include <sgcl/txt/family.h>   // or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct segments;  // text() -> string_slice; implies sgcl::family::enumerable<string_slice>
}
```

The family of the texts cut into the pieces a boundary rule of Unicode gives: whatever walks the slices of the text
in the order of the text, keeps the text, and declares the family in one line. Its members are
[graphemes](../graphemes/README.md), [word_breaks](../word_breaks/README.md), [words](../words/README.md),
[sentences](../sentences/README.md) and [line_breaks](../line_breaks/README.md). The rule, and which pieces a range
passes over (`words`: the runs between the words), are the member's. The family is static: a function over it takes
the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<txt::family::segments> auto&` may call, beside what the implication
brings.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `text()` | `text() const`, convertible to `string_slice` | the text cut | required | constant |

`count` and `empty` are each class's own, not the family's.

## Implications

`segments` implies [enumerable\<string_slice\>](../../core/family/enumerable.md): every member is a range
whose elements are slices of the text, `begin()` and `end()` and range-for, and a function over any range of pieces
of a text takes it. The pieces' questions (`contains`, `index_of`, `starts_with` and the rest) are core's
[mixin::container_ops](../../core/mixin/container_ops/README.md), which every member derives.

## Provider

None. The walk is the member's, the questions about the pieces core's.

## Value

None. Nothing in the library keeps a range whose type it does not know.

## The form of a function

- A function over any cut text takes the full class, `const req::declares<txt::family::segments> auto& s`, and walks
  it or calls `s.text()`; the class's own member runs, a static call, and nothing is made at the call. A function that
  needs only the pieces asks for `const req::declares<sgcl::family::enumerable<string_slice>> auto&`, and takes
  the three ranges of [occurrences](occurrences.md) too.
- A test checks membership with `static_assert(req::declares<T, txt::family::segments>)`, and its negation for a type
  outside the family: a [bidi_runs](../bidi_runs/README.md), a class of the program with the members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<txt::family::segments>;`, `text()` and the members of an
`enumerable<string_slice>`, whose contract the implication asks too; every function of the form above takes it
then.

## Satisfied by

- [graphemes](../graphemes/README.md), [word_breaks](../word_breaks/README.md), [words](../words/README.md),
  [sentences](../sentences/README.md), [line_breaks](../line_breaks/README.md);
- a class with the line and the members.

Not by [bidi_runs](../bidi_runs/README.md), whose pieces come in the order they are drawn, each with its level (it
declares core's `enumerable<value_type>` alone); not by [runes](../../core/runes/README.md), whose elements are code
points, nor by a range of occurrences ([fold_matches](../fold_matches/README.md)), nor by a class with the same
members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// Any text cut into pieces: the pieces between bars
void show(const req::declares<txt::family::segments> auto& pieces) {
    for (const auto& piece : pieces) {
        print("{}|", piece);
    }
    println("  ({})", pieces.count());
}

int main() {
    string text = "Hi there. Bye now.";
    show(txt::words(text));
    show(txt::sentences(text));
    show(txt::line_breaks(text));
    println("{} {}", req::declares<txt::graphemes, txt::family::segments>,
            req::declares<txt::bidi_runs, txt::family::segments>);
}
```

Output:

```text
Hi|there|Bye|now|  (4)
Hi there. |Bye now.|  (2)
Hi |there. |Bye |now.|  (4)
true false
```

## See also

- [The families of txt](README.md)
- [occurrences](occurrences.md): the other ranges of pieces of a text
- [enumerable](../../core/family/enumerable.md): the family of core the ranges imply
- [req::declares](../../core/req/declares.md)
