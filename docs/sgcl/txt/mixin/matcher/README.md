[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md)

# sgcl::txt::mixin::matcher\<D\>

```cpp
#include <sgcl/txt/mixin/matcher.h>   // or <sgcl/txt.h>

namespace sgcl::txt::mixin {
    template<class D>
    class matcher;
}
```

`sgcl::txt::mixin::matcher<D>` is the provider of [family::matcher](../../family/matcher.md), the patterns prepared
once and asked of many texts. Every one has `contains(text)`, whether the pattern occurs in the text — of a set,
whether any of its patterns does. [searcher](../../searcher/README.md) searches the bytes,
[fold_searcher and normalized_searcher](../../fold_searcher/README.md) search blind to case and to the way the text was
written, [multi_searcher](../../multi_searcher/README.md) many literals at once, [regex](../../regex/README.md) and
[regex_set](../../regex_set/README.md) one regular expression and several; all six derive it. The class declares the
family in its own `families` line; the provider declares nothing. It has no virtual function and no state of its own.

The provider gives the one body that is the same in several members: [contains](contains.md) as `find` from the
start, found or not, for the members whose `find` answers with an `optional` — `multi_searcher`, `fold_searcher` and
`normalized_searcher`. What else each answers is its own: `find` gives a byte position (`searcher`), an
[occurrence](../../occurrence.md) (`fold_searcher`, `normalized_searcher`), a
[literal_match](../../literal_match.md) (`multi_searcher`) or a [match](../../match/README.md) with
its groups (`regex`), and a `regex_set` has no `find` but [matches](../../regex_set/matches.md); `pattern()` is the one
pattern, `pattern(i)` one of a set's. `searcher`, `regex` and `regex_set` declare their own `contains`, which hides
the provider's: a `searcher`'s compares a position with `npos`, and a regex answers in the library without making a
match.

## Rules

- **What the class gives.** `D` names itself as the argument (`class regex : public mixin::matcher<regex>`), declares
  [family::matcher](../../family/matcher.md) in its own line, and has either a `find` of a text that answers with an
  `optional`, for the provider's `contains`, or a `contains` of its own. The provider reaches the class through
  `self()`, a cast of itself to `D`. Its constructor checks the class: one that keeps the provider's `contains` gives a
  `find(text)` answering an `optional`, or the class fails to compile with "sgcl::txt::mixin::matcher: the class gives
  no find(text) answering an optional, which contains(text) is made of, and no contains(text) of its own (the contract
  of family::matcher)"; a class with a `contains` of its own (`searcher`, `regex`, `regex_set`) needs no `find`. The
  provider's `contains` is `noexcept` where the class's `find` is.
- **The class's own method wins.** A class's own `contains` hides the provider's by ordinary lookup, as C++ hides a
  base's name.
- **An empty base.** The class keeps its size and its layout. The provider's default constructor is public, its
  copy constructor and assignment protected: it is copied only with its class, never taken by value apart from it.
- **One text form.** Every member's `contains` only reads the text, and takes it as one
  [string_view](../../../core/aliases.md), the standard's view, read where it lies: a string or a piece of one, a
  `std::string`, a literal, a `const char*` or `char*`, each up to its NUL; a null pointer or an array without a NUL
  is no text there, as for `std::string_view`. A member whose answer holds pieces of the text (`regex::find`,
  `regex::all`) takes the pair of a `const string&` and a `const string_slice&` under a name of its own.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The pattern that derives the provider and names itself as the argument (`class regex : public mixin::matcher<regex>`). It declares [family::matcher](../../family/matcher.md) in its own line, and has a `find(string_view)` answering with an `optional` or a `contains` of its own. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [contains](contains.md) | checks whether the pattern, or one of them, occurs in a text |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// A matcher of the program: a run of digits; contains comes from the provider
// over find
class digits
: public txt::mixin::matcher<digits> {
public:
    using families = sgcl::families<txt::family::matcher>;

    optional<size_t> find(string_view text) const {
        for (size_t i = 0; i < text.size(); ++i) {
            if (uint8_t(text[i] - '0') <= 9) {
                return i;
            }
        }
        return nullopt;
    }
};

int main() {
    digits number;
    println("{} {}", number.contains("Straße 9"), number.contains("Straße"));
}
```

Output:

```text
true false
```

## See also

- [family::matcher](../../family/matcher.md): the contract, and the form a function takes
- [prepared_text](../prepared_text/README.md): the other side, a text prepared once
- [the mixins of txt](../README.md)
