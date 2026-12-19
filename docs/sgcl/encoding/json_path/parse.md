[sgcl](../../README.md) › [encoding](../README.md) › [json_path](README.md)

# sgcl::encoding::json_path::parse

```cpp
static expected<json_path, error> parse(const string& query) noexcept;
```

A query of [RFC 9535](https://www.rfc-editor.org/rfc/rfc9535) compiled: its grammar, white space only where the RFC
allows it (between segments, inside brackets and filters, never before `$` or after the last segment), its strings
in either quote with JSON's escapes, and its types (§2.4.3), each refused here, not when the query runs.

## How it works

The query is read twice: once to count what the compiled query will hold (its lists then allocated once at about
their size), then character by character into segments, selectors and, for each filter, code in reverse Polish
notation (the [README](README.md#how-it-works)); the query keeps its text for [to_string](to_string.md). The count
takes a character only where the grammar lets it make what it is counted for — a `[` where a segment may start and a
selector follows, a `.` before a name or `*` — so the characters that cannot make anything reserve nothing. A
segment is held twice while it compiles, on the parser's own list until its query ends and then on the query's:
about 80 bytes a `[0]`, 56 a `.a`. A level of nesting — a filter's query, its filter, a parenthesis, a function's
argument — is a frame on a stack of the parser's own on the heap, never a call on the thread's stack, so any depth
is compiled on any thread. The memory is linear in the query: at most 48 bytes a level of parentheses and 160 a
level of filters while it compiles (a million levels of filters, a text of 4 MB, take about 125 MB), and the
compiled query keeps at most about 100 bytes a filter. A pattern given to `match` or `search` as a literal is
compiled here, once: its program's length is counted off the pattern's tree first, so a pattern past what is left of
the query's budget is refused before any of its program is written, and a program kept takes its exact room, 16
bytes an instruction, its classes by their bytes.

## Parameters

| Parameter | Description |
|---|---|
| `query` | the query |

## Return value

The query, or the [error](../error/README.md) with its offset in the query: `syntax` for what the grammar does not
allow (a segment, a selector, an integer with a leading zero or past I-JSON's range, an escape, a lone surrogate) or
the types do not (a non-singular query compared or passed as a value, a value used as a test, an unknown
function), `unexpected_end` for a string not closed, `limit_exceeded` at the pattern whose program takes the
query's patterns past 20 000 instructions and 2 for every byte of the query in all, or whose compile takes them
past 1 100 000 steps and 64 for every byte (each distinct pattern counted once; `(x{100}){150}` alone is 15 003
instructions, `(((){46}){46}){46}` 3 instructions but 199 001 steps, a repetition of nothing turning; a pattern's
classes, `.` among them, count by their bytes, 16 to an instruction; a pattern past txt::regex's own 20 000
instructions is no program wherever it stands, matches nothing and takes nothing of the budget). Filters, parentheses
and function calls are taken at any depth.

## Complexity

Linear in the size of the query, in time and in memory.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* q : {"$.a[01]", "$[?@.* == 1]", "$[?length(@)]", "$[?count(@.*) == 1]"}) {
        auto p = encoding::json_path::parse(q);
        println("{}: {}", q, p ? string("compiled") : p.error().message());
    }
}
```

Output:

```text
$.a[01]: offset 4: an integer with a leading zero, or -0
$[?@.* == 1]: offset 3: a query that may select more than one node compared (only names and indexes are singular)
$[?length(@)]: offset 3: a function that gives a value used as a test: compare it
$[?count(@.*) == 1]: compiled
```

## See also

- [select, nodes](select.md)
- [sgcl::encoding::json_path](README.md)
