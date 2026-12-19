[sgcl](../../../README.md) › [txt](../../README.md) › [mixin](../README.md)

# sgcl::txt::mixin::prepared_text\<D\>

```cpp
#include <sgcl/txt/mixin/prepared_text.h>   // or <sgcl/txt.h>

namespace sgcl::txt::mixin {
    template<class D>
    class prepared_text;
}
```

`sgcl::txt::mixin::prepared_text<D>` is the provider of [family::prepared_text](../../family/prepared_text.md), the
texts prepared once — folded ([folded_text](../../folded_text/README.md)), decomposed
([normalized_text](../../folded_text/README.md)) or weighed by a collator
([collated_text](../../collated_text/README.md)) — and asked about many patterns, each as a text or as the member's
`searcher_type`, a pattern prepared the same way. What it gives is the question whose answer is the same in all
three, [contains](contains.md): whether the pattern occurs at all. The class declares the family in its own
`families` line; the provider declares nothing.

It has no virtual function and no state of its own. The rest follows what a match is — an
[occurrence](../../occurrence.md) over code points, a [collator::match](../../collator-match.md) over the
collator's elements — and stays with the classes: `find` of a pattern from a position, `count`, `text`, `size`,
`empty`.

## Rules

- **What the class gives.** `D` names itself as the argument
  (`class collated_text : public mixin::prepared_text<collated_text>`), declares
  [family::prepared_text](../../family/prepared_text.md) in its own line, and has `find` of a `string` and, for the
  prepared form, a `searcher_type` and `find` of it. The provider reaches the class through `self()`, a cast of itself
  to `D`. Its constructor checks the class: one without a `find(pattern)` answering an `optional` fails to compile with
  "sgcl::txt::mixin::prepared_text: the class gives no find(pattern) answering an optional, which contains(pattern) is
  made of (the contract of family::prepared_text)", and one without a `text()` with "sgcl::txt::mixin::prepared_text:
  the class gives no text() (the contract of family::prepared_text)".
- **The member's own kind.** The prepared form of `contains` takes the class's `searcher_type`: a
  [fold_searcher](../../fold_searcher/README.md) for a `folded_text`, a
  [normalized_searcher](../../fold_searcher/README.md) for a `normalized_text`, a
  [collated_searcher](../../collated_searcher/README.md) for a `collated_text`. A pattern of another kind does not
  compile; a `collated_searcher` of another collator is weighed again with the text's own, as the class's `find` does.
- **As `find` answers.** `contains(p)` is the class's `find(p)` from the start, found or not: an empty pattern is
  found, a pattern of which a collator looks at nothing is not.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a prepared text keeps its size and layout, and its copies and moves stay as `noexcept` as they were.
The provider's default constructor is public, its copy constructor and assignment protected, so that it is copied
only with its class.
Both forms of `contains` are inline in the header and call the class's own `find` of the same pattern, with no
virtual call; they compile to the code the classes' own bodies did. Asked as a text, the pattern is prepared on the
call, as `find` prepares it; a program that asks one pattern of many texts prepares it once and passes the
`searcher_type`.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The prepared text that derives the provider and names itself as the argument (`class collated_text : public mixin::prepared_text<collated_text>`). It declares [family::prepared_text](../../family/prepared_text.md) in its own line and gives `searcher_type` and `find` of a `searcher_type` and of a `string`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [contains](contains.md) | checks whether a pattern occurs in the text |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

// A text of the program prepared once, in lower case; contains comes from the
// provider over find
class lowered_text
: public txt::mixin::prepared_text<lowered_text> {
public:
    using families = sgcl::families<txt::family::prepared_text>;

    explicit lowered_text(const string& text) : _text(text.to_lower()) {}

    optional<size_t> find(string_view pattern) const {
        size_t at = _text.find(string(pattern).to_lower());
        if (at == string::npos) {
            return nullopt;
        }
        return at;
    }

    const string& text() const {
        return _text;
    }

private:
    string _text;
};

int main() {
    lowered_text menu("Zoe ordered Creme Brulee");
    println("{} {} {}", menu.contains("CREME"), menu.contains("tea"), menu.text());
}
```

Output:

```text
true false zoe ordered creme brulee
```

## See also

- [family::prepared_text](../../family/prepared_text.md): the contract, and the form a function takes
- [folded_text, normalized_text](../../folded_text/README.md), [collated_text](../../collated_text/README.md): the
  texts that derive it
- [matcher](../matcher/README.md): the other side, a pattern prepared once
- [the mixins of txt](../README.md)
