[sgcl](../../README.md) › [encoding](../README.md) › [json_path](README.md)

# sgcl::encoding::json_path::select, nodes

```cpp
vector<json> select(const json& value) const noexcept;                                       // (1)
vector<node> nodes(const json& value) const noexcept;                                        // (2)
expected<vector<json>, error> select(const json& value, const options& o) const noexcept;    // (3)
expected<vector<node>, error> nodes(const json& value, const options& o) const noexcept;     // (4)
```

1. The values the query selects in the value, in the query's order ([rules](README.md#rules)).
2. The same, each with its normalized path: a [node](../json_path-node.md).
- (3–4) The same within the bound of `o` ([options](../json_path-options.md)): the work the run may do, counted in
  nodes, at most `max_nodes`: the nodes it visits or selects in all, each selector's, each element a filter tests
  and the work of its test (a string read or compared, or a number kept as its text, a node for every 64 bytes; a
  regular expression's run a node for every 64 bytes times instructions, an instruction that reads a class counting
  that class's items too, five times each under `(?i)`; each pair of values two arrays or objects compare), its filters' queries included, and (4) a node
  more for every whole 32 bytes of the path of each node a segment selects; for a query or a value from outside.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value the query starts at, its `$` |
| `o` | the bound of the run |

## Return value

- (1–2) The values or the nodes; none when nothing is selected.
- (3–4) The same, or the [error](../error/README.md) `limit_exceeded` (without a place) when the run's work
  counted in nodes passes `o.max_nodes`.

## Complexity

For each segment, linear in the nodes it is given and the children it looks at; a descendant segment visits every
node under them, on a stack of its own (a value nested deeper than a thread's stack is walked); a filter runs its
expression for each child. (3–4) stop within one selector's nodes or one step of a filter's test after `o.max_nodes`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::json::parse(R"({"o": {"j": 1, "k": 2}, "a": [5, 3, [{"j": 4}]]})").value();
    encoding::json_path js("$..j");
    println(js.select(doc).size());
    for (const auto& n : js.nodes(doc)) {
        println("{} {}", n.path, n.value.to_string());
    }
}
```

Output:

```text
2
$['o']['j'] 1
$['a'][2][0]['j'] 4
```

## See also

- [json_path::options](../json_path-options.md)
- [json::query](../json/query.md)
- [sgcl::encoding::json_path](README.md)
