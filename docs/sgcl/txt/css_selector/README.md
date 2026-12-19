[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::css_selector

```cpp
#include <sgcl/txt/css.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class css_selector;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::css_selector` is a selector of CSS read once and asked of the elements of a parsed
[html_document](../html_document/README.md): what `querySelectorAll` takes in a browser, and jsoup, goquery and
BeautifulSoup's `select`. [select](select.md) gives the descendant elements that match, in document order,
[select_first](select_first.md) the first, [matches](matches.md) whether one element does. For a selector the
program writes, [html_node::select](../html_node/select.md) and [html_document::select](../html_document/select.md)
take its text directly; one that comes from outside is read by [parse](parse.md), which says why it is not a selector.
Go's and Python's standard libraries have none.

What is read is Selectors Level 3 and the pseudo-classes of Level 4 that a static document answers:

| Kind | Selectors |
|---|---|
| simple | `*`, `div`, `#id`, `.class`, `[attr]`, `[attr=v]`, `~=`, `\|=`, `^=`, `$=`, `*=`, and Level 4's `i` and `s` flags (`[type=Text i]`) |
| combinators | `a b`, `a > b`, `a + b`, `a ~ b`; a list of selectors with `,` |
| structure | `:root`, `:scope`, `:empty`, `:first-child`, `:last-child`, `:only-child`, `:first-of-type`, `:last-of-type`, `:only-of-type`, `:nth-child(An+B)` with Level 4's `of S`, `:nth-last-child`, `:nth-of-type`, `:nth-last-of-type` |
| logic | `:not()` of a list, `:is()` and `:where()` (forgiving: what they cannot read is dropped), `:has()` of relative selectors (`:has(> img)`, `:has(+ p)`), not inside another `:has()` |
| states | `:link`, `:any-link`, `:checked`, `:disabled`, `:enabled`, `:required`, `:optional`, `:read-only`, `:read-write`, `:lang()`, `:defined` |

The pseudo-classes of a user or a browser (`:hover`, `:focus`, `:visited`, `:target`, `:valid`…) are read and match
nothing. A pseudo-element (`::before`) selects no element and is refused, and so is a namespace (`svg|rect`).

## Rules

- A handle of one word to the read selector, shared by copying ([operator==](operator_cmp.md) says whether two are
  one); a moved-from selector is the same selector, a move of the word being a copy. Nothing about it changes once
  it is read, and any number of threads ask one at once.
- A `css_selector` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::css_selector>` and `atomic_ref<txt::css_selector>`, compared by identity.
- **The empty handle.** A default-constructed css_selector holds none (`!s`): `operator bool` and `==` work on it,
  and every other operation throws `std::logic_error` ("sgcl::txt::css_selector: an operation on an empty handle
  (default-constructed)") at the call. A css_selector is given to it by an assignment.
- Names of elements of HTML and of attributes are compared without ASCII case, the names of SVG and MathML elements
  with it (`foreignObject`); values with case, but for the attributes HTML lists as compared without it (`type`,
  `lang`, `rel`…) and under the `i` flag; classes and ids with case.
- An element matches by its whole place in the document: `div p` selected below a `section` finds a `p` whose `div`
  is above the `section`, as in the DOM.
- A template's contents are not searched, as in the DOM.
- **The stack.** The match goes a call deeper for each compound a combinator reaches and for each selector nested in
  a pseudo-class, as deep as [parse](parse.md) lets a selector be (256 compounds chained, 32 nested), and looks first
  at the stack the thread has left: where it is under the library's reserve (32 KB in an optimized build, 64 KB in
  one with assertions, 256 KB under a sanitizer), [select](select.md), [select_first](select_first.md) and
  [matches](matches.md), and the forms of [html_node](../html_node/README.md) and
  [html_document](../html_document/README.md) over them, throw `bad_expected_access<selector_error>` at byte 0
  ("sgcl::txt::css_selector: selectors nested deeper than this thread's stack holds") and return nothing of their
  result; nothing runs off the end of the stack. A program that selects elements to remove sees the failure instead
  of a selection that lacks some. [inline_css](../inline_css.md) keeps the rule in the `<style>` instead. How deep a
  small stack holds depends on the build: a compound of a descendant or a subsequent combinator takes about 190
  bytes of the stack optimized and 540 without optimisation, a nesting of `:is` of eight compounds about 1.5 and
  5.7 KB, so on a thread of 128 KB an optimized build matches the deepest selector parse reads (about 50 KB) and one
  without optimisation does not; the main thread (8 MB) and macOS's other threads (512 KB) hold it in every build
  without a sanitizer.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](css_selector.md) | a selector that holds none, or reads a selector written in the program |
| `(destructor)` | drops the reference to the read selector |
| [parse](parse.md) | reads a selector from outside, or says why it is not one (static) |

#### Matching

| Function | Description |
|---|---|
| [select](select.md) | the descendant elements that match, in document order |
| [select_first](select_first.md) | the first of them |
| [matches](matches.md) | checks whether an element matches |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the complex selectors of the list |
| [specificity](specificity.md) | the specificity of one of them |
| [text](text.md) | the selector's text |
| [operator bool](operator_bool.md) | whether the handle holds a selector |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one read selector |

## Complexity

Reading is linear in the length of the selector. Matching an element walks its ancestors and siblings as the
combinators say, right to left; the positions among siblings are worked out once per parent. A selection (or a
match) whose walks pass 4096 steps, and 16 for each element it has asked, remembers from then on, per element, what
the ancestors and the earlier siblings matched, so that it stays linear in the elements times the compounds of the
selector. A `:has` walks only where its relative selector can match: the children for `:has(> img)`, the next
element (and its subtree, when a descendant combinator follows) for `:has(+ p)`, as many levels down as its `>` say
when it has no descendant combinator, otherwise the subtree below, or the siblings after and their subtrees. Past
the same threshold its answer for an element is kept for every element that asks again, and a `:has` of one
compound (`:has(img)`, `:has(~ p)`) shares its walks between the elements, so that it stays linear. One of several
compounds walks once for each element it is asked of: up to the elements times the depth of the document for one
led by a descendant, `>` or `+` combinator (`:has(a img)`), and up to the square of the elements for one led by
`~`, or by `+` followed by `+` or `~` before any step down (`:has(~ a b)`).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto doc = txt::html_document::parse(
        "<div class=item><a href=/a>first</a></div><div class=item><span>no link</span></div>"
        "<div class=item><a href=/c>third</a></div>");
    txt::css_selector links("div.item > a[href]");
    for (auto a : links.select(doc)) {
        println("{} {}", *a.attribute("href"), a.text());
    }
    println(doc.select("div:not(:has(a))").size());
}
```

Output:

```text
/a first
/c third
1
```

## See also

- [html_node::select](../html_node/select.md), [html_document::select](../html_document/select.md)
- [selector_error](../selector_error/README.md): why a text is not a selector
- [html_document](../html_document/README.md)
- [sgcl::txt](../README.md)
