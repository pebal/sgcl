[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::avro_schema

```cpp
#include <sgcl/encoding/avro.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class avro_schema;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::avro_schema` is an [Apache Avro](https://avro.apache.org/docs/1.12.0/specification/) 1.12 schema:
parsed from its JSON, or made from a program's type ([of](of.md)). Its named types are resolved once, when it is
made; it answers its [Parsing Canonical Form](canonical.md) and its CRC-64-AVRO [fingerprint](fingerprint.md), and
it is what [avro](../avro/README.md)'s encodings and the [office](../../office/README.md) module's container files
read and write by.

## Rules

- Immutable, a handle of one word: a copy shares it, and any number of threads use it at once.
- Every type of the specification: the primitives, records, enums, arrays, maps, unions, fixed, with namespaces,
  aliases and defaults; the logical types (decimal, uuid, date, the times and timestamps, local timestamps,
  duration) on their underlying types. A logical type on a type it does not fit is ignored, as the specification
  says, and the type stays.
- What a parse refuses: JSON that is no schema, a name used before it is defined or defined twice, a union of two
  unnamed types of one kind or of a union, an enum's default that is none of its symbols, a decimal's precision or
  scale past 2^31 - 1 (`invalid_value`), defaults that encode past 4096 and 16 bytes a byte of the text
  (`limit_exceeded`). A decimal the specification calls invalid (a precision that is no positive integer, a scale
  that is no integer from 0 to the precision) is ignored, and its underlying type stays.
- A field's default that does not encode in its type is kept as a fault, not refused: an encoding or a resolution
  that needs it fails with its reason (`"a default that holds itself"` for one made of fields' defaults that come
  back to it), and [can_read](../avro/can_read.md) answers no.
- A default-constructed schema is empty: `false` as a [bool](operator_bool.md), and a schema no encoding takes.

## How it works

The JSON is read into a graph of nodes by an explicit stack, not by recursion, in the order the specification
defines names (depth first, a name defined before it is used), so a schema nested to any depth — `{"type": {...}}`
wrapped in itself too — is read on any thread's stack. Names are kept in a tree; an enum's symbols, a record's field
names and a union's branches are sorted to find the ones given twice, and past 16 the order is kept for the lookups
of the encodings and of resolution (4 bytes a symbol or a field, 8 an alias; a union 8 bytes a branch, by name and
by type, with each type's first branch), as is every named type's aliases by their unqualified names (8 bytes an
alias). Smaller ones are scanned.

Each node keeps the least bytes a datum of it takes, which a container file's reader uses to bound the records a
block may declare, and its walk, the values any datum of it walks (a record 1 and its fields' walks), which the
decodings charge first; both are found by one pass over the edges from records to their fields' types, an explicit
stack. A record that holds itself through records alone has no finite datum: its walk is past any bound, and a datum
of it is refused when read. Every field's default is encoded once, when the schema is parsed (a default made of other
fields' defaults takes their bytes), at most 4096 and 16 bytes a byte of the text in all, so an encoding or a
resolution copies its bytes. The canonical form is written by another explicit stack, once, when the schema is made.
The graph is managed memory, as the schema's state is (the nodes, their names, aliases, children, fields, symbols and
orders, a large union's index), and so is the plan of a resolution between two schemas, a step a node, that a
container file's reader keeps: nothing of a schema or a plan lies in plain memory, and the collector's trigger counts
a schema let go of until it is collected. A field's name, a symbol, and a name or alias the JSON gives in full are
the parsed JSON's strings, shared and not copied; a name the namespace completes is a string of its own. The schema
keeps the text it is given, so [to_string](to_string.md) and [canonical](canonical.md) return strings it holds,
without a copy.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](avro_schema.md) | an empty schema, or one of its JSON text |
| [parse](parse.md) | a schema of its JSON text (static) |
| [of](of.md) | the schema of a program's type (static) |

#### Observers

| Function | Description |
|---|---|
| [canonical](canonical.md) | its Parsing Canonical Form |
| [fingerprint](fingerprint.md) | the CRC-64-AVRO of its canonical form |
| [to_string](to_string.md) | its JSON as it was given |
| [full_name](full_name.md) | the root's full name |
| [operator bool](operator_bool.md) | whether it is a schema |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto schema = encoding::avro_schema::parse(R"({
        "type": "record", "name": "Point", "namespace": "geo",
        "fields": [{"name": "x", "type": "double"}, {"name": "y", "type": "double"}]
    })").value();
    println(schema.full_name());
    println(schema.canonical());
    println("{:016x}", schema.fingerprint());
}
```

Output:

```text
geo.Point
{"name":"geo.Point","type":"record","fields":[{"name":"x","type":"double"},{"name":"y","type":"double"}]}
88d03518a58e18e0
```

## See also

- [avro](../avro/README.md): a datum encoded and decoded
- [office::avro_file_reader](../../office/avro_file_reader/README.md): container files
- [sgcl::encoding](../README.md)
