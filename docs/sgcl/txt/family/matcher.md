[sgcl](../../README.md) › [txt](../README.md) › [family](README.md)

# sgcl::txt::family::matcher

```cpp
#include <sgcl/txt/family.h>   // or <sgcl/txt.h>

namespace sgcl::txt::family {
    struct matcher;  // contains(string_view) const -> bool
}
```

The family of the patterns prepared once and asked of many texts: whatever answers whether its pattern, or one of
its patterns, occurs in a text, and declares the family in one line. Its members are
[searcher](../searcher/README.md) (the bytes), [fold_searcher and normalized_searcher](../fold_searcher/README.md)
(blind to case, to the way the text was written), [multi_searcher](../multi_searcher/README.md) (many literals),
[regex](../regex/README.md) and [regex_set](../regex_set/README.md). How the pattern was prepared and what else each
answers — a byte position, an occurrence, a literal's match, a match with its groups, the indices of a set — are the
member's. The family is static: a function over it takes the full class and calls its operations through its own
type.

## Contract

What a function over `const req::declares<txt::family::matcher> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `contains(text)` | `contains(string_view) const`, exactly `bool` | whether the pattern, or one of a set's, occurs in the text, read where it lies | required; [mixin::matcher](../mixin/matcher/README.md) gives it over the class's `find` | the member's search: linear in the text for the literals and the sets, a regex's by its engine |

`find`, `count`, `pattern()` and a set's `matches` are each class's own, not the family's: what a match is differs
from member to member. The contract does not ask `noexcept`: the `contains` of `regex_set`, `multi_searcher`,
`fold_searcher` and `normalized_searcher` is `noexcept`, that of `searcher` and `regex` throws `std::logic_error`
on an empty handle (default-constructed).

## Implications

`matcher` implies nothing and is implied by nothing.

## Provider

[mixin::matcher\<D\>](../mixin/matcher/README.md) gives [contains](../mixin/matcher/contains.md) as the class's
`find` from the start, found or not, for the members whose `find` answers with an `optional` (`fold_searcher`,
`normalized_searcher`, `multi_searcher`); `searcher`, whose `find` gives a position, and `regex` and `regex_set`,
which answer without making a match, declare their own, which hide it. The provider's `contains` costs what the
class's `find` from the start costs, and is `noexcept` where that `find` is, as it is for all three members.

The provider's constructor checks the class: one that keeps the provider's `contains` gives a `find(text)` answering an
`optional`, or the class fails to compile with "sgcl::txt::mixin::matcher: the class gives no find(text) answering an
optional, which contains(text) is made of, and no contains(text) of its own (the contract of family::matcher)"; a class
with a `contains` of its own (`searcher`, `regex`, `regex_set`) needs no `find`.

## Value

None. Nothing in the library keeps a pattern whose type it does not know.

## The form of a function

- A function over any pattern takes the full class, `const req::declares<txt::family::matcher> auto& m`, and calls
  `m.contains(text)`; the class's own member or its provider's runs, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, txt::family::matcher>)`, and its negation for a type
  outside the family: a [fuzzy_pattern](../fuzzy_pattern/README.md), a class of the program with `contains` and no
  line.

## A class of the program

A class joins by the line, `using families = sgcl::families<txt::family::matcher>;`, and a `contains`, its own or
the provider's over a `find` that answers with an `optional`; every function of the form above takes it then.

## Satisfied by

- [searcher](../searcher/README.md), [fold_searcher, normalized_searcher](../fold_searcher/README.md),
  [multi_searcher](../multi_searcher/README.md), [regex](../regex/README.md), [regex_set](../regex_set/README.md), and a
  class derived from one;
- a class with the line and `contains`.

Not by [collated_searcher](../collated_searcher/README.md), which searches nothing itself (a
[collated_text](../collated_text/README.md) is asked about it), [fuzzy_pattern](../fuzzy_pattern/README.md), which
scores rather than finds, or [replacer](../replacer/README.md); not by a [prepared text](prepared_text.md), nor by a
class with the same members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// Any pattern: how many of the lines of a log it occurs in
size_t lines_with(const req::declares<txt::family::matcher> auto& pattern, const string& log) {
    size_t n = 0;
    for (const auto& line : log.split('\n')) {
        n += pattern.contains(line);
    }
    return n;
}

int main() {
    string log = "GET /index 200\nGET /admin 403\nPOST /login 500\nget /INDEX 200";
    println("{}", lines_with(txt::searcher("/index"), log));
    println("{}", lines_with(txt::fold_searcher("/index"), log));
    println("{}", lines_with(txt::regex(" [45][0-9][0-9]$"), log));
    println("{}", lines_with(txt::regex_set({"admin", "login"}), log));
    println("{} {}", req::declares<txt::multi_searcher, txt::family::matcher>,
            req::declares<txt::fuzzy_pattern, txt::family::matcher>);
}
```

Output:

```text
1
2
2
2
true false
```

## See also

- [The families of txt](README.md)
- [mixin::matcher](../mixin/matcher/README.md): the provider of `contains`
- [prepared_text](prepared_text.md): the other side, a text prepared once
- [req::declares](../../core/req/declares.md)
