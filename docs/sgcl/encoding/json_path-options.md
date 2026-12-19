[sgcl](../README.md) › [encoding](README.md) › [json_path](json_path/README.md)

# sgcl::encoding::json_path::options

```cpp
#include <sgcl/encoding/json_path.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json_path {
    public:
        struct options {
            size_t max_nodes = size_t(1) << 20;
        };
    };
}
```

`sgcl::encoding::json_path::options` is the bound of a run of [select, nodes](json_path/select.md) given them: the
work the run may do, counted in nodes. A query of a few bytes can select far more nodes than its value holds —
`$..*..*..*` selects about n·d² of a value of n nodes nested d deep — or visit far more: a filter with a query
from the root (`$[?$..x]`) walks the whole value for every node tested, n² visits that select nothing, and filters
from the root one inside another (`$[?$[?$[?1==2]]]`) test n^d elements of a value of n. RFC 9535
(§4) asks a bound of a query from outside. A
program sets it by name: `q.select(doc, {.max_nodes = 1000})`. The forms without options have no bound.

## Rules

- Counted are the nodes each segment of the query selects, every segment's and each of its selectors' (`$[*,*]`
  selects a value's children twice and counts them twice), each element a filter tests (and the element it keeps,
  as a node it selects), and each node a descendant segment (`..`) visits, its start among them; those of the
  queries inside its filters too, each time a filter runs them.
  The root a query starts at is not counted for itself. A run of exactly `max_nodes` gives its answer; one more is
  `errc::limit_exceeded`, the error without a place.
- The work inside a filter's test is counted too, as xpath counts a string-value it reads: a string `length` reads
  costs 1 and a node for every 64 bytes; two strings compared, 1 and a node for every 64 bytes of the shorter; two
  numbers, nothing, but a number kept as its text (an integer past 64 bits) is read again at every comparison, 1 and
  a node for every 64 of the digits so kept; two arrays or objects compared, each pair of values the comparison walks
  (strings and numbers among them as above); booleans and nulls, nothing. A test that reads a long string of the
  root's (`$.a[?length($.s) > 0]`) reads it again for every element, so its cost is the string's length times the
  elements tested.
- A regular expression runs in time linear in the text times its program (the machine keeps every alternative
  alive at once and never goes back), so `match` and `search` cost 1 and a node for every 64 of the text's bytes times
  the program's instructions: `search($.s, "(x{100}){150}")`, 15 003 instructions, over 40 KB costs 9.4 million
  nodes, refused under the default bound before it runs. A pattern written in the query is compiled once, with it; a
  pattern taken from the value (`match(@, $.p)`) is compiled once a run for each distinct pattern (16 of them kept;
  past that, for each test) and costs, when it is compiled, 1, a node for every 64 of its bytes, a node for every 4
  of its instructions (a program's memory, 16 bytes an instruction) and a node for every 64 steps of the compile (a
  repetition of nothing turns without an instruction); the compile stops where the bound would. A query's own
  patterns may compile to 20 000 instructions and 2 for every byte of the query in all, in 1 100 000 steps and 64
  for every byte, each distinct pattern once; past that the query is refused with `errc::limit_exceeded` at the
  pattern.
- In `nodes` every node a segment selects, in the last segment and in those before it, costs a node more for
  every whole 32 bytes of its normalized path. A path is as long as its node is deep (`$[0][0]…`), so without that
  a bound of 2^20 nodes would let `$..*..*` over 500 arrays one in another hold paths of 1.5 KB each, gigabytes. A
  short path (`$[9]`, `$['name']`) costs nothing more, and `select` counts no paths; but a single node with a long
  key can be refused by `nodes` under a small `max_nodes` that `select` keeps (a key of 200 bytes makes a path of
  205, 7 nodes). The unit is half of xpath's 64 bytes a node for a text it copies: these paths are held in the
  answer, not read and dropped.
- The count is checked before the nodes of each selector are made, before each element a filter tests, before a
  string is read or compared, during a comparison of arrays or objects, and as each node is visited, so a run past
  the bound stops within one selector's nodes or one step of a filter's test, never at the end of a walk, a segment
  of many selectors, a long string or a selection that grows without end.

## Member objects

| Member | Description |
|---|---|
| `size_t max_nodes = size_t(1) << 20` | a run's work in nodes ([rules](#rules)); past it `errc::limit_exceeded` |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::json::parse("[[1, 2], [3, [4, 5]]]").value();
    encoding::json_path all("$..*");
    auto within = all.select(doc, {.max_nodes = 17});   // 9 nodes visited, 8 selected
    println("{}", within.value().size());
    auto past = all.select(doc, {.max_nodes = 16});
    println("{}", past.error().code() == encoding::errc::limit_exceeded);
}
```

Output:

```text
8
true
```

## See also

- [select, nodes](json_path/select.md)
- [sgcl::encoding::json_path](json_path/README.md)
