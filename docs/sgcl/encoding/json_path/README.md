[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::json_path

```cpp
#include <sgcl/encoding/json_path.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json_path;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json_path` is a JSONPath query of [RFC 9535](https://www.rfc-editor.org/rfc/rfc9535), compiled once
and run over any number of [json](../json/README.md) values: `$.store.book[?@.price < 10].title`. Immutable, one word
shared by copying and by moving (the query moved from is the same), never empty (the default constructor makes the
query `$`). [select](select.md) gives the values a query selects, [nodes](select.md) the same with their
normalized paths, `$['store']['book'][0]`. Go's standard library has no JSONPath; [json::query](../json/query.md) is
the one-line form of a query run once.

## Rules

- **The whole of RFC 9535**: the root `$`, names (`.name`, `['name']`), the wildcard `*`, indexes (`[-1]` from
  the end), slices (`[start:end:step]`), filters (`[?@.price < 10]`) with `==`, `!=`, `<`, `<=`, `>`, `>=`, `&&`,
  `||`, `!` and parentheses, descendants (`..`), and the functions `length`, `count`, `match`, `search` and
  `value`. A query inside a filter starts at the node tested (`@`) or at the root (`$`).
- **Compared as the RFC compares**: a query that selects nothing is Nothing, and two Nothings are equal; `<` and
  its kin compare two numbers or two strings and are false for anything else; arrays and objects are equal by value.
- **Refused when compiled, never when run**: a query the RFC calls not well typed — a query that may select more
  than one node compared or passed as a value, a function that gives a value used as a test, a test compared, an
  unknown function — is an error of [parse](parse.md), with its offset.
- **match and search** take I-Regexp ([RFC 9485](https://www.rfc-editor.org/rfc/rfc9485)), run by
  [txt::regex](../../txt/regex/README.md) in linear time: `match` the whole string, `search` anywhere; `.` is any
  character but a line break; a pattern that is no I-Regexp matches nothing, as the RFC says. A pattern written in
  the query is compiled with it, each distinct one once; their programs may hold 20 000 instructions and 2 for
  every byte of the query in all (a counted repetition spells a few bytes out to thousands; a class, `.` among
  them, counts by its bytes, 16 to an instruction), and their compiles take 1 100 000 steps and 64 for every byte; a
  query past either is refused by [parse](parse.md) with `limit_exceeded`.
- **The order of the nodes** is the query's: the selectors of a segment in order, the elements of an array in order,
  the members of an object in their order, and under `..` each node before the nodes under it.
- **A query from outside is bounded**: integers within I-JSON's ±(2^53 − 1), as the RFC asks, and, given
  [options](../json_path-options.md), the work a run may do, counted in nodes: those it visits or selects, the
  elements its filters test
  (`$..*..*..*` selects about n·d² nodes of a value of n nodes d deep, `$[?$..x]` visits n²), and their paths in
  `nodes`: `limit_exceeded` past `max_nodes`.
- **Any depth, on any thread**: filters, parentheses and function calls at any depth, and chains of `&&` and `||` of
  any length, cost memory in proportion to the query's length and never the thread's stack (How it works). A pattern
  of `match` or `search` is [txt::regex](../../txt/regex/README.md)'s, which compiles and matches it by recursion: it
  nests at most 64 groups (one deeper matches nothing), and those take more than 128 KB of stack in a Debug build.

## How it works

[parse](parse.md) reads the query once, character by character: the compiled query keeps the text as it was given
(for [to_string](to_string.md)), a list of segments, each of selectors, and for each filter its logical expression as
code in reverse Polish notation — its operands (a literal, a query, a function), then the operator — in which `&&`
and `||` jump past the rest of their operands once one decides. A level of nesting (a filter's query, its filter, a
parenthesis, a function's argument) is a frame of a few dozen bytes on a stack the parser keeps on the heap, not a
call on the thread's stack. Compiling costs memory linear in the query: at most 48 bytes a level of parentheses and
160 a level of filters while it compiles, the compiled query's lists sized from a count over its text made first,
at most about 100 bytes a filter, segment or selector, 8 an operator, besides the text, the names and the literals.
The compiled query's lists are managed memory, so a query let go of is counted by the collector's trigger.

A run ([select](select.md), [nodes](select.md)) takes the segments in turn over the nodes the one before selected,
the nodes of every query on one stack the run allocates once a call and reuses; a segment without filters is taken
in one loop over them, a descendant segment over a stack of the nodes still to visit. A filter runs its code for
each element or member over a stack of values, and a query in it runs as one more frame on the run's own stacks,
each kind of frame holding only its own fields: a filter in a query in a filter costs two frames and the nodes they
are at, at most 384 bytes a level of filters and nothing a level of parentheses (their code is in reverse Polish
notation), never the thread's stack. A node is a handle of the value and, for [nodes](select.md), its path; an
element tested by a filter is a handle copied, not the value. A descendant segment's nodes still to visit keep their
value, their level and their step from the parent (an index, or the member's own name, shared), and the path of the
node visited is made in one buffer the walk keeps, each level's path its parent's and one step: a path is a string
only for a node selected, never one for every node waiting, so a long key over many elements or a value nested deep
costs memory linear in it, not a copy of the key for each node. A query is compiled once and run on any number of
values; [json::query](../json/query.md) compiles it each time.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `node` | a value selected and its normalized path: [json_path::node](../json_path-node.md) |
| `options` | the bound of a run, the nodes it may select: [json_path::options](../json_path-options.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](json_path.md) | the query `$`, or one compiled from text |
| [parse](parse.md) | a query of RFC 9535 compiled (static) |
| [to_string](to_string.md) | the query as it was given |

#### Lookup

| Function | Description |
|---|---|
| [select, nodes](select.md) | the values the query selects, with their paths |
| [singular](singular.md) | whether the query selects at most one node |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::json::parse(R"({"limit": 10, "store": {"book": [
        {"title": "Sayings of the Century", "price": 8.95},
        {"title": "Sword of Honour", "price": 12.99}]}})").value();
    encoding::json_path cheap("$..book[?@.price < $.limit].title");
    for (const auto& n : cheap.nodes(doc)) {
        println("{} {}", n.path, n.value.to_string());
    }
}
```

Output:

```text
$['store']['book'][0]['title'] "Sayings of the Century"
```

## See also

- [json::query](../json/query.md): a query run once
- [json](../json/README.md): the values a query runs over
- [sgcl::encoding](../README.md)
