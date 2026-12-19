[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::regex_set

```cpp
#include <sgcl/txt/regex_set.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class regex_set
    : public mixin::matcher<regex_set> {
    public:
        using families = sgcl::families<family::matcher>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::regex_set` is many patterns asked of a text at once, RE2's `Set`: [matches](matches.md) gives the indices
of the patterns found anywhere in the text, in one walk over it however many patterns there are. It is what a router
over many paths, the classes of the lines of a log, a filter of many words or the rules of a lexer ask; Go has
nothing for it, and asking each of the [regex](../regex/README.md)es in turn walks the text once a pattern. A set says
which patterns match, not where: the regex of one of them finds the place.

The patterns are those of a [regex](../regex/README.md), each compiled as a regex is and then joined into one program
whose matches say which pattern they end. The machine walks the text once with the threads of every pattern alive
together and marks each pattern whose match it reaches, so the time is the length of the text times the length of
all the patterns' programs, linear as a regex's, and the walk stops when every pattern is marked. Literals written in
the program are checked where it is compiled, `regex_set routes{"^/users/\\d+$", "^/orders/"}`; patterns that arrive
while it runs go through [compile](compile.md).

## Rules

- A handle of one word to the compiled patterns, shared by copying ([operator==](operator_cmp.md) says whether two are
  one); a moved-from set is the same set, a move of the word being a copy. Nothing about it changes once it is made, and
  any number of threads ask one set at once. The patterns, their parts, the joined program and the pattern each
  instruction is of are managed memory, which the collector's trigger counts, as a regex's program is; the program is
  bounded as [compile](compile.md) says, 320 000 instructions at most.
- A `regex_set` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::regex_set>` and `atomic_ref<txt::regex_set>`, compared by identity.
- A pattern is a pattern of a [regex](../regex/README.md): no backreference and no lookaround, the flags written in it
  (`(?i)`), `^` and `$` the ends of the text unless `(?m)`.
- The index of a pattern is its place in the list; the same pattern twice is two indices.
- A default-constructed `regex_set` is the set of no patterns: [size](size.md) is 0 and it matches nothing;
  `regex_set{}` is the same. It is a set like any other, with no empty handle to test for.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](regex_set.md) | the set of no patterns, or a set of literal patterns |
| [compile](compile.md) | a set from patterns given while the program runs, or why one is not a pattern (static) |
| [size](size.md) | the number of patterns |
| [pattern](pattern.md) | a pattern by its index |
| [matches](matches.md) | the indices of the patterns found in a text |
| [contains](contains.md) | checks whether any of the patterns is in a text |

#### From txt::mixin::matcher

`regex_set` declares [family::matcher](../family/matcher.md), the patterns prepared once and asked of many texts,
and derives its provider ([mixin::matcher](../mixin/matcher/README.md)). The mixin's
`contains` is hidden by the class's own [contains](contains.md), which answers in the library without making a
match.

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two sets share one compiled program |

## Complexity

[matches](matches.md) and [contains](contains.md) are linear in the length of the text times the length of all the
programs; [compile](compile.md) linear in the length of the patterns.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex_set rules{"^GET ", "^POST ", "(?i)error", "\\b5\\d\\d\\b", "user=\\w+"};
    for (const char* line : {"GET /index.html 200", "POST /login 503 Error user=jan", "PUT /x 201"}) {
        println("{}: {}", line, rules.matches(line));
    }
}
```

Output:

```text
GET /index.html 200: [0]
POST /login 503 Error user=jan: [1, 2, 3, 4]
PUT /x 201: []
```

## See also

- [regex](../regex/README.md): one pattern, its matches and their groups
- [regex_error](../regex_error/README.md): why a pattern was refused
- [sgcl::txt](../README.md)
- [family::matcher](../family/matcher.md),
  [mixin::matcher](../mixin/matcher/README.md): the family it declares and its provider
