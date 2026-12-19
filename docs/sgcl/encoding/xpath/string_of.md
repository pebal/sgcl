[sgcl](../../README.md) › [encoding](../README.md) › [xpath](README.md)

# sgcl::encoding::xpath::string_of, number_of, boolean_of

```cpp
string string_of(const xml& tree) const noexcept;                                       // (1)
double number_of(const xml& tree) const noexcept;                                       // (2)
bool boolean_of(const xml& tree) const noexcept;                                        // (3)
expected<string, error> string_of(const xml& tree, const options& o) const noexcept;    // (4)
expected<double, error> number_of(const xml& tree, const options& o) const noexcept;    // (5)
expected<bool, error> boolean_of(const xml& tree, const options& o) const noexcept;     // (6)
```

The value of the expression over the tree, converted as XPath's own functions convert it.

1. As `string()`: of a node-set the string-value of its first node, of a number §4.2's text (`NaN`, `Infinity`,
   an integer without a point, the shortest digits that read back), `true` or `false`.
2. As `number()`: a string read by §4.4 (white space around, an optional minus, digits with a point; anything else
   NaN), a boolean as 1 or 0.
3. As `boolean()`: a node-set that is not empty, a number that is neither zero nor NaN, a string that is not empty.
- (4–6) The same within the bound of `o` ([options](../xpath-options.md)): the nodes the run visits on its axes and
  the predicates it evaluates, at most `max_nodes`, for an expression or a tree from outside.

## Parameters

| Parameter | Description |
|---|---|
| `tree` | the node under the root the expression starts at |
| `o` | the bound of the run |

## Return value

- (1–3) The value.
- (4–6) The same, or the [error](../error/README.md) `limit_exceeded` (without a place) when the run does more than
  `o.max_nodes`.

## Complexity

Linear in the size of the tree to lay it out (with the `namespace` axis, also in the namespaces in scope at each
element), then the evaluation of the expression, as [select](select.md) says; (4–6) stop within one walk of an axis
or one string-value past `o.max_nodes`. `contains`, `substring-before` and `substring-after` are linear in their two
strings.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse("<r><p>8.5</p><p>4</p><p>x</p></r>").value();
    println(encoding::xpath("sum(//p[number(.) = number(.)])").number_of(doc));
    println(encoding::xpath("//p[last()]").string_of(doc));
    println(encoding::xpath("1 div 3").string_of(doc));
    println(encoding::xpath("//p[. > 5]").boolean_of(doc));
}
```

Output:

```text
12.5
x
0.3333333333333333
true
```

## See also

- [select, nodes](select.md)
- [xpath::options](../xpath-options.md)
- [sgcl::encoding::xpath](README.md)
