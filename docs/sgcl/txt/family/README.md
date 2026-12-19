[sgcl](../../README.md) › [txt](../README.md) › family

# sgcl::txt::family

```cpp
#include <sgcl/txt/family.h>   // namespace sgcl::txt::family; or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct matcher;         // contains(text)
    struct prepared_text;   // contains(pattern), find(pattern), text()
    struct occurrences;     // text(), pattern(); implies enumerable<string_slice>
    struct segments;        // text(); implies enumerable<string_slice>
    struct renderer;        // T::parse(source), T::parses(source), render(value)
    struct renderer_set;    // render(name, value)
}
```

The families of txt say which classes of the module do one thing with one meaning: a pattern prepared once and asked
of many texts, a text prepared once and asked about many patterns, every occurrence of a pattern in a text as a
range, a text cut into the pieces a boundary rule gives, a template rendered with a value, and templates that call
one another rendered by name. A **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)): its tag is an empty type in `sgcl::txt::family`, and a class
says which families it belongs to in one line in its body:

`using families = sgcl::families<txt::family::matcher>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members is
refused where it is passed, the error saying that the family's contract is not met. All six are **static**: a matcher is
asked per text, a prepared text per pattern, a range walked per piece, a template rendered per value, and every member
is the library's or the program's own class, which a function takes whole and calls by name; the class's own method is
the one that runs, a static call, and nothing is made at the call. No family has a value.

Two families imply core's: every member of [occurrences](occurrences.md) and of [segments](segments.md) is a range
whose elements are slices of the text, so it is a full
[enumerable\<string_slice\>](../../core/family/enumerable.md) too, and a function over any range of pieces of a
text takes the eight of them.

Four **providers** ([the mixins of txt](../mixin/README.md)) are where shared code lives:
[mixin::matcher](../mixin/matcher/README.md) and [mixin::prepared_text](../mixin/prepared_text/README.md), `contains`
as a `find` from the start, found or not; [mixin::renderer](../mixin/renderer/README.md), `parses` over the class's
`parse`; [mixin::renderer_set](../mixin/renderer_set/README.md), the render of a value of the program through a view
of its type. A class derives one and keeps the line that declares its family; the provider declares nothing.
`occurrences` and `segments` have no provider: their questions about the elements are core's
[mixin::container_ops](../../core/mixin/container_ops/README.md).

## The rules

- **One line declares.** A class lists every family of txt it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout, and costs nothing at run time.
- **The static form.** A function over any member takes the full class, `const req::declares<txt::family::x> auto&`:
  every operation of the six contracts is `const`. A renderer's `parse` and `parses` are static, asked of a type:
  `template<class R> requires req::declares<R, txt::family::renderer>`.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call.
- **No value.** Nothing in the library keeps a member whose type it does not know.
- **A function's constraint names what its body uses.** The contract promises its own members; what only some
  members have (`matches` of a `regex_set`, the groups of a `regex`'s match, `starts_with` of a `collated_text`,
  `count` of a range) is asked for separately, or through the implied `enumerable`.
- **A class of the program** joins a family by the line and the contract's members, with or without the provider;
  every function of the form above takes it then as it takes the library's.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. A class
  derived from a `regex`, a `searcher` or a `stencil_set` is one; one derived from a `stencil` is not, since its
  `parse` gives a `stencil`, not the derived class.
- **Written with `txt::`.** The tags stand in `sgcl::txt::family` and the providers in `sgcl::txt::mixin`, beside
  core's `sgcl::family` and `sgcl::mixin`: under `using namespace sgcl;` they are `txt::family::matcher` and
  `txt::mixin::matcher`, while a bare `family::` is core's. A file that also writes `using namespace sgcl::txt;` finds
  a bare `family::` and `mixin::` ambiguous, and writes them in full.
- **A test** checks membership with `static_assert(req::declares<T, txt::family::matcher>)`, and its negation for a
  type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of txt, each with its page: the contract as a table, the implications, the provider, the members, and the
form a function and a test take.

| Family | Header | Description |
|---|---|---|
| [matcher](matcher.md) | `family.h` | a pattern prepared once and asked of many texts: `searcher`, `fold_searcher`, `normalized_searcher`, `multi_searcher`, `regex`, `regex_set`; the provider `mixin::matcher` |
| [occurrences](occurrences.md) | `family.h` | every occurrence of a pattern in a text, as a range: `fold_matches`, `normalized_matches`, `collated_matches` |
| [prepared_text](prepared_text.md) | `family.h` | a text prepared once and asked about many patterns: `folded_text`, `normalized_text`, `collated_text`; the provider `mixin::prepared_text` |
| [renderer](renderer.md) | `family.h` | a template rendered with a value: `stencil`, `html_stencil`; the provider `mixin::renderer` |
| [renderer_set](renderer_set.md) | `family.h` | templates that call one another, rendered by name: `stencil_set`, `html_stencil_set`; the provider `mixin::renderer_set` |
| [segments](segments.md) | `family.h` | a text cut into the pieces a boundary rule gives: `graphemes`, `word_breaks`, `words`, `sentences`, `line_breaks` |

## What each class declares

| Class | Declares |
|---|---|
| [fold_matches, normalized_matches](../fold_matches/README.md), [collated_matches](../collated_matches/README.md) | `occurrences` (and so `enumerable<string_slice>`) |
| [folded_text, normalized_text](../folded_text/README.md), [collated_text](../collated_text/README.md) | `prepared_text` |
| [graphemes](../graphemes/README.md), [word_breaks](../word_breaks/README.md), [words](../words/README.md), [sentences](../sentences/README.md), [line_breaks](../line_breaks/README.md) | `segments` (and so `enumerable<string_slice>`) |
| [regex_matches](../regex_matches/README.md), [bidi_runs](../bidi_runs/README.md) | core's `enumerable<value_type>` alone |
| [searcher](../searcher/README.md), [fold_searcher, normalized_searcher](../fold_searcher/README.md), [multi_searcher](../multi_searcher/README.md), [regex](../regex/README.md), [regex_set](../regex_set/README.md) | `matcher` |
| [stencil](../stencil/README.md), [html_stencil](../html_stencil/README.md) | `renderer` |
| [stencil_set](../stencil_set/README.md), [html_stencil_set](../html_stencil_set/README.md) | `renderer_set` |

The module's errors ([regex_error](../regex_error/README.md), [stencil_error](../stencil_error/README.md) and the
rest) declare [sgcl::family::error](../../core/family/error.md), the family of the library's errors. Of no family of
txt, each for its reason: [collated_searcher](../collated_searcher/README.md), which searches nothing itself (a
`collated_text` is asked about it), [fuzzy_pattern](../fuzzy_pattern/README.md), which scores rather than finds,
[replacer](../replacer/README.md), [message_format](../message_format/README.md), a message of a catalog, and
[collator](../collator/README.md).

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of txt](../mixin/README.md): the four providers
- [sgcl::txt](../README.md)
- `tests/txt/families.cpp`: every member, the families both ways, every operation through the family's form
