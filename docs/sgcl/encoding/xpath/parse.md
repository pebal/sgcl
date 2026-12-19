[sgcl](../../README.md) › [encoding](../README.md) › [xpath](README.md)

# sgcl::encoding::xpath::parse

```cpp
static expected<xpath, error> parse(const string& expression) noexcept;                                           // (1)
static expected<xpath, error> parse(const string& expression, const map<string, string>& namespaces) noexcept;    // (2)
```

An expression of XPath 1.0 compiled: its tokens as §3.7 tells them apart (`*` and `div` are operators after a value
and names elsewhere), its grammar, and the types of its arguments, all checked here and never when it runs.

1. Without prefixes: a name with a prefix other than `xml` is an error.
2. The prefixes bound to namespaces.

## How it works

The text is read twice: once to check its tokens and count what the compiled expression will hold, so that an error
of the tokens is reported first wherever it stands and the expression's lists are allocated once at their size; then
token by token as the parser asks, no token kept. The expression keeps its text (for [to_string](to_string.md)), its
names and literals, and code in reverse Polish notation, the predicates of each step or filter pieces of code of
their own (the [README](README.md#how-it-works)). A level of nesting — a parenthesis, a predicate, a function's
argument — is an entry on a stack of the parser's own on the heap, never a call on the thread's stack, so any depth
is compiled on any thread. The memory is linear in the expression: at most 24 bytes a level of parentheses and 160 a
level of predicates while it compiles (a million parentheses, a text of 2 MB, take about 8 MB), and the compiled
expression keeps at most about 128 bytes a step or predicate.

## Parameters

| Parameter | Description |
|---|---|
| `expression` | the expression |
| `namespaces` | each prefix and its namespace's URI |

## Return value

The expression, or the [error](../error/README.md) with its offset: `syntax` for the grammar, a function the core
library has not or with the wrong number of arguments, a node-set function of something that is no node-set, `|`, a
predicate or `/` after something that is no node-set, a prefix bound to nothing, a variable; `unexpected_end` for an
expression cut short or a literal not closed. Parentheses, predicates and chains of operators are taken at any depth.

## Complexity

Linear in the size of the expression, in time and in memory.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* e : {"//book[1", "count('a')", "//c:x", "$price > 1", "foo()"}) {
        println(encoding::xpath::parse(e).error().message());
    }
}
```

Output:

```text
offset 8: unexpected end of the expression, expected ']'
offset 6: count() of something that is no node-set
offset 2: the prefix 'c' is bound to no namespace
offset 0: a variable: nothing binds variables here
offset 0: a function XPath 1.0's core library has not
```

## See also

- [select, nodes](select.md)
- [sgcl::encoding::xpath](README.md)
