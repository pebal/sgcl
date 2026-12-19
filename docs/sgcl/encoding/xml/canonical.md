[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::canonical, canonicalize

```cpp
string canonical() const;                                                                           // (1)
string canonical(const canonical_options& o) const;                                                 // (2)
static expected<string, error> canonicalize(const string& document);                                // (3)
static expected<string, error> canonicalize(const string& document, const canonical_options& o);    // (4)
```

The canonical form of XML, the bytes XML Signature digests: [Canonical XML 1.0](https://www.w3.org/TR/2001/REC-xml-c14n-20010315),
[1.1](https://www.w3.org/TR/xml-c14n11/) and [Exclusive XML Canonicalization 1.0](https://www.w3.org/TR/xml-exc-c14n/).
UTF-8; every element written with its start and end tag; its namespace declarations sorted by prefix, then its
attributes by namespace and local name; a declaration its nearest written ancestor already rendered left out (the
exclusive method renders only the ones the element and its attributes use, and the prefixes of
InclusiveNamespaces); `&`, `<`, `>` and CR escaped in text, `&`, `<`, `"`, tab, LF and CR in attribute values;
comments only in the #WithComments forms.

1. Canonical XML 1.1 of this node as the element of a document.
2. By the [options](../xml-canonical_options.md): the method, the comments, and a subtree of this tree alone, with the
   namespaces and the `xml:` attributes its ancestors give it, or a subtree left out.
3. The document read with its white space and canonicalized as (1), with the instructions around its root.
4. The document read with its white space, and with its comments for a #WithComments form, then canonicalized as (2),
   with the instructions and those comments around its root.

A tree [parse](parse.md) reads with the default [options](../xml-options.md) has no white space between elements,
which is part of a document's canonical form: (3) and (4) read the text as a canonicalization needs; a tree to sign
is read with `keep_whitespace`. What stands outside the document element (instructions, comments) is not in a tree,
nor in (1) and (2); (3) and (4) write it as Canonical XML writes a document: each instruction or comment before the
root followed by a line break, each after it preceded by one. The XML declaration, the DOCTYPE and the white space
outside the root are no part of a canonical form.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the method, the comments, the prefixes, the subtree, the subtree left out |
| `document` | the text of a document |

## Return value

- (1–2) The canonical form; empty for `xml()`, and when the subtree lies inside the subtree left out.
- (3–4) The canonical form, or the [error](../error/README.md) of a text that does not read.

## Complexity

Linear in the size of the tree, with a sort of the declarations each element renders and of the attributes it
has, and one of the `inclusive_prefixes`; the namespaces in scope and that list are looked at whole only at the
apex. The `xml:base` an apex inherits (1.1) is joined in time linear in the length of its ancestors' bases.

## Exceptions

- (2) `invalid_argument` when the subtree or the subtree left out is no node of this tree.
- (4) `invalid_argument` when the options name a subtree or one left out: no node of the text's tree exists yet.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = R"(<doc xmlns:a="urn:a" xmlns:b="urn:b" z="2" a:y="1">
  <e/> <a:f b="3"/><!-- c -->
</doc>)";
    println(encoding::xml::canonicalize(text).value());
    encoding::xml::options read;
    read.keep_whitespace = true;
    auto doc = encoding::xml::parse(text, read).value();
    encoding::xml::canonical_options o;
    o.method = encoding::xml::canonical_method::exclusive;
    o.subtree = doc.child("a:f");
    println(doc.canonical(o));
}
```

Output:

```text
<doc xmlns:a="urn:a" xmlns:b="urn:b" z="2" a:y="1">
  <e></e> <a:f b="3"></a:f>
</doc>
<a:f xmlns:a="urn:a" b="3"></a:f>
```

What stands around the root, with the comments of a #WithComments form:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = "<?xml version=\"1.0\"?>\n<?xml-stylesheet href=\"a.xsl\"?>\n"
                  "<doc/>\n<!-- end -->\n";
    encoding::xml::canonical_options o;
    o.comments = true;
    println(encoding::xml::canonicalize(text, o).value());
}
```

Output:

```text
<?xml-stylesheet href="a.xsl"?>
<doc></doc>
<!-- end -->
```

## See also

- [canonical_options](../xml-canonical_options.md), [canonical_method](../xml-canonical_method.md)
- [canonical_algorithm](canonical_algorithm.md)
- [to_string](to_string.md)
- [sgcl::encoding::xml](README.md)
