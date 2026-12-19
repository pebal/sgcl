[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::xpath

```cpp
#include <sgcl/encoding/xpath.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xpath;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xpath` is an expression of [XPath 1.0](https://www.w3.org/TR/1999/REC-xpath-19991116/), compiled once
and run over any number of [xml](../xml/README.md) trees: `/catalog/book[@id='b2']/title`, `sum(//inv:line/@amount)`.
Immutable, one word shared by copying. Java, .NET and Python's lxml have it in their standard libraries; Go has none.
[select](select.md) gives the tree nodes a location path selects, [nodes](select.md) every node of it with attributes
and namespace nodes, [string_of](string_of.md) and its kin the value of an expression of any type;
[xml::select](../xml/select.md) is the one-line form.

## Rules

- **The whole of XPath 1.0**: the thirteen axes (`child`, `descendant`, `parent`, `ancestor`, `following-sibling`,
  `preceding-sibling`, `following`, `preceding`, `attribute`, `namespace`, `self`, `descendant-or-self`,
  `ancestor-or-self`) and their abbreviations (`//`, `.`, `..`, `@`), the node tests, predicates by position and by
  value, `or`, `and`, the comparisons as §3.4 makes them, `+`, `-`, `*`, `div`, `mod`, `|`, and the 27 functions of
  the core library.
- **The root is the document above the node given**: `/` is the root, `/catalog` the node itself when it is named
  `catalog`. [xml::parse](../xml/parse.md) gives the root element; what stands outside it is not in the tree.
- **Names by namespace**: a name with a prefix is matched by the namespace the program binds the prefix to
  (`{{"inv", "urn:invoice"}}`), whatever prefix the document uses; a name without one is in no namespace, as XPath
  1.0 says, also in a document with a default namespace. The prefix `xml` is always bound.
- **Refused when compiled**: the grammar, a function the core library has not or with the wrong number of arguments,
  `count`, `sum` and the name functions of something that is no node-set, `|`, a predicate or `/` after something that
  is no node-set, a prefix bound to nothing, a variable (nothing binds them here) — an error of [parse](parse.md), at
  its offset.
- **Numbers as XPath writes them**: `string(1 div 3)` is `0.3333333333333333`, the digits that tell the double from
  every other, never an exponent (`0.000001`, not `1e-06`); `number('1e3')` is NaN, as §4.4 has no exponent. libxml2
  writes fifteen digits and exponents and reads them; this reads as the Recommendation does.
- **The following axis of an attribute** starts at its element's children, which come after the attribute in
  document order and are no descendants of it (§5); libxml2 starts after the element.
- **No DTD**: [id()](select.md) finds the elements of an `xml:id`.
- **An expression from outside is bounded**: given [options](../xpath-options.md), the nodes a run visits on its
  axes and the predicates it evaluates (`//*[.//*[.//*[@x]]]` visits about n^k nodes of a tree of n for k predicates
  one in another): `limit_exceeded` past `max_nodes`. The forms without options have no bound.
- **Any depth, on any thread**: a chain of operators of any length and parentheses, predicates and function
  calls at any depth cost memory in proportion to the expression's length, never the thread's stack (How it works):
  128 KB of stack is enough for any expression.

## How it works

[parse](parse.md) reads the expression token by token: the compiled expression keeps the text as it was given (for
[to_string](to_string.md)), its names and literals, and code in reverse Polish notation — operands, then the operator
— in which `or` and `and` jump past their right operand when the left one decides, and the predicates of each step or
filter are pieces of code of their own. A level of nesting is an entry on a stack the parser keeps on the heap, not a
call on the thread's stack: a parenthesis a mark of 8 bytes among the operators waiting, a predicate or a function's
argument a frame of a few dozen. Compiling costs memory linear in the expression: at most 24 bytes a level of
parentheses and 160 a level of predicates while it compiles, the compiled expression's lists sized from a count of
the tokens made first (nothing allocated twice its size for its life), at most about 128 bytes a step or predicate,
16 an operator or a number, besides the text, the names and the literals. The compiled expression's lists, its names
and literals among them, are managed memory, so an expression let go of is counted by the collector's trigger.

A run ([select](select.md), [nodes](select.md), [string_of](string_of.md)) first lays the tree out once, in document
order, then runs the code by a loop over a stack of values. A step's predicate runs as a piece of code for each node
the step considers, and a path in it, with predicates of its own, as frames on stacks the run keeps on the heap,
each kind of frame holding only its own few fields and the node-sets they work on in one stack of node numbers: a
path in a predicate in a path costs a few frames a level, at most 384 bytes a level of predicates, never the
thread's stack. The stacks grow once a call and are reused for every node; a string a function
makes, a node-set it gives, a step over the preceding axes and a comparison of two node-sets allocate as their sizes
ask. The string-value of an element or of the root is a view, not a copy: the first one a run reads lays the
document's text out once, in document order (a subtree's texts lie together there), so the values of elements one
inside another share their bytes, and a comparison of two node-sets holds views of them. A positional step run from
many nodes makes an index of its test once a run, one for each distinct axis and test, which steps of the same test
share. An expression is compiled once and run over any number of trees; [xml::select](../xml/select.md) compiles it
each time.

The memory of a run is linear in the tree and the expression, but its time is not: predicates one inside another over
descendant axes multiply (k of them visit about n^k nodes of a tree of n), and a path from the root in a predicate
walks the tree for every node tested, and a string-value of the root read for every node reads the document's
text each time. A run counts the nodes its steps visit, the predicates it evaluates and the string-values it reads
(the subtree walked and the bytes read), and the forms with [options](../xpath-options.md) stop with
`limit_exceeded` past `max_nodes` (a million by default), within one walk of an axis or one string-value; an
expression or a tree that comes from outside — a request, a file, a user — is run through them, never through the
forms without a bound, which may run for hours.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `kind` | the kind of a node: [xpath::kind](../xpath-kind.md) |
| `result_type` | the type of an expression's value: [xpath::result_type](../xpath-result_type.md) |
| `node` | a node of a result, its kind, name and string-value: [xpath::node](../xpath-node.md) |
| `options` | the bound of a run, the nodes it may visit: [xpath::options](../xpath-options.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](xpath.md) | the expression `/`, or one compiled from text |
| [parse](parse.md) | an expression of XPath 1.0 compiled, its prefixes bound (static) |
| [to_string](to_string.md) | the expression as it was given |

#### Lookup

| Function | Description |
|---|---|
| [select, nodes](select.md) | the nodes of a node-set |
| [string_of, number_of, boolean_of](string_of.md) | the value as a string, a number, a boolean |
| [type](type.md) | the type of the expression's value |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse(R"(<i:invoice xmlns:i="urn:invoice">
        <i:line amount="10.5">pens</i:line><i:line amount="2">paper</i:line></i:invoice>)").value();
    map<string, string> ns{{"inv", "urn:invoice"}};
    encoding::xpath total("sum(/inv:invoice/inv:line/@amount)", ns);
    println(total.number_of(doc));
    for (const auto& line : encoding::xpath("//inv:line[@amount > 5]", ns).select(doc)) {
        println(line.text());
    }
}
```

Output:

```text
12.5
pens
```

## See also

- [xml::select](../xml/select.md): an expression run once
- [xml](../xml/README.md): the tree an expression runs over
- [json_path](../json_path/README.md): the same for JSON
- [sgcl::encoding](../README.md)
