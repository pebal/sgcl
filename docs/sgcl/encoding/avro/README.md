[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::avro

```cpp
#include <sgcl/encoding/avro.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct avro;
}
```

`sgcl::encoding::avro` is a datum of [Apache Avro](https://avro.apache.org/docs/1.12.0/specification/) 1.12: a
value encoded in the binary encoding of an [avro_schema](../avro_schema/README.md) and decoded from it, as a
program's type (through its `describe` or a [mapper](../../core/mapper/README.md)) or as a
[json](../json/README.md) of Avro's JSON encoding; a datum written with one schema read as another (schema
resolution); a datum framed as a single object with its schema's fingerprint. The object container files, blocks of
records with a codec, are [office](../../office/README.md)'s. Python's fastavro and Java's Avro read and write the
same bytes.

## Rules

- A struct of static functions: it holds nothing.
- The binary encoding has no names or tags: a datum is read only by the schema it was written with (the writer's),
  or through a reader's schema the writer's resolves to ([can_read](can_read.md)).
- A decoding refuses what the schema does not allow — a union's branch past its types, an enum's index past its
  symbols, a negative length, bytes left after the datum — and says where (the byte), never throwing on its input.
  An encoding of a value its schema does not fit is the program's mistake and throws (a value past an `int`'s range
  under `int`, an unsigned 64-bit one of 2^63 or more under `long`). An enum without names takes the schema of its
  underlying type ([avro_schema::of](../avro_schema/of.md)).
- A view's value form is written and read where the view stands, as [json](../json/README.md) writes and reads it:
  an entry's own view over that entry's values, through its `optional`s, containers and a map's values, the view of
  the call over every value of its type; [avro_schema::of](../avro_schema/of.md) gives the schema of what
  [encode](encode.md) writes through the view. A form over a map's key type is not applied: a key is its type's text.
- Resolution as the specification says: fields by name (a field the writer lacks takes the reader's default, one
  the reader lacks is skipped), aliases, promotions (`int` to `long`, `float`, `double`; `long` to `float`,
  `double`; `float` to `double`; `string` and `bytes` both ways), enums by symbol (the reader's default for one it
  lacks), unions by branch; named types match by full name or alias. A writer's field is read into the first
  reader field of its name or with it as an alias; two writer fields read into one reader field (one by its name,
  the other by an alias) do not resolve.

## How it works

A decoding into json and a resolution keep their place on an explicit stack, so a datum of a recursive schema nests
as deep as `max_depth` on the heap. A decoding into a type and an encoding of one follow the type's operations and
recurse, their depth held to 128 levels; a record's fields are matched to the schema's once a type, and a record of
the first two levels costs no allocation. A count or a length in the data is believed only as far as the bytes left
can hold it.

In an optimized build a level of that recursion takes some 260 to 320 bytes of stack decoding and 280 to 490 encoding
(a record that holds itself through an array the least; through a pointer the most decoding, whose level holds the
object it leads to, and through a map the most encoding), at the limit at most 41 KB and 62 KB: within a 128 KB stack.
Without optimisation a level takes about 0.75 to 1 KB decoding and 0.9 to 1.2 KB encoding, under a sanitizer several
times that. So from eight levels down each array, map and record first asks whether the stack left
below its frame is under the reserve the library keeps for the deepest frames (32 KB, 64 KB in a build with
assertions, 256 KB under a sanitizer), and if it is, the walk stops before the stack ends: a decoding fails with
`depth_limit` and an encoding throws `std::invalid_argument`, both with "values nested past what the thread's stack
holds". The first eight levels do not ask; below them the question is one comparison a container, the thread's bounds
read once a walk; on a stack that is not the thread's own it never stops the walk. An optimized build walks the 128
levels on a 128 KB thread whose caller leaves it 90 KB; a build without optimisation refuses the deepest values there
and walks them on 512 KB; a build under a sanitizer needs a larger stack still.

The program's code runs inside a typed walk (a view's getter, a mapper's setter, a type's `to_text` or
`from_text`, a `describe` run on each object of a class with virtual functions, a map key's `to_text` or `from_text`,
the operations of a container of the program's own type) and may change the value the walk stands in. The walk keeps
no place that such code could take away unchecked, but for two limits of the library's own operations: an element
erased from its own set, list or map written by the container's own iteration while it is written
([encode](encode.md)), and a text value assigned into a
place its own `from_text` destroyed, with what held it ([decode](decode.md)). An element of a `vector`, a `deque` or a `flat_set` is
noted by its index and found by it again after such code ran, a set's, a list's and a map's elements are walked
inside the container's own iteration (but for a set's or a list's of std's whose elements a view's value form stands
over, written from copies made first, a map's of std's under one, written from copies of its entries in its own
order, and a set, a list or a map of the library's whose elements run such code, held by their nodes:
[encode](encode.md)), an object a `tracked_ptr` leads to is held by a tracked word on the walk's
stack while it is written or read, and after the program's code ran the walk reads again the places it stands in
(each open element's container's count and the element's place, each open `optional`'s value) before it reads them;
one that changed throws `std::logic_error`. A block whose set, list or map the code shrank or grew under the
iteration gets the count of the elements written. A record whose fields run no code of the program pays one
comparison a field.

What a datum walks is bounded by its bytes, whatever the schema's shape: at most 1024 values, its schema's free
walk (the values any datum of its root walks — a record's fields, its nested records' fields — at most 1024 and 16 a
byte of the schema's text) and 16 a byte of the datum. The root's whole walk is charged first, then each block of an
array or a map its count times its item's walk and each union value its branch's walk; past the bound the decoding
stops with `limit_exceeded`. So the work is linear in the datum and the schema's text: a schema that uses one named
type twice a level (2^k values from k levels of text) makes a datum of no bytes walk no more than its text allows,
and a record that holds itself through records alone, which has no finite datum, is refused when read.

A resolution follows a plan of the pairs of the writer's and the reader's types: each pair the datum reaches is
made and checked once — a record's writer fields mapped to the reader's, the reader union's branch found, the
reader's defaults taken as the bytes the schema encoded them to when it was parsed — so a value costs its own bytes,
not a search through the schemas. Making the pairs is bounded by the two schemas' texts (at most 16 steps a byte of
them and 4096, so at most a pair a byte of the texts); past it the resolution stops with `limit_exceeded`. A
union's branch past 16 branches, an enum's symbol past 16 symbols and a record's field past 16 fields or aliases
are found by a binary search in an order the schema keeps; smaller ones are scanned.

## Member functions

#### The binary encoding

| Function | Description |
|---|---|
| [encode](encode.md) | a value of a type (static) |
| [decode](decode.md) | a value of a type, by the writer's schema or through a reader's (static) |

#### The JSON encoding

| Function | Description |
|---|---|
| [encode_json](encode_json.md) | a json of the JSON encoding into the binary one (static) |
| [decode_json](decode_json.md) | the binary encoding as a json (static) |
| [to_json_text](to_json_text.md) | the binary encoding as JSON text (static) |

#### Single objects and resolution

| Function | Description |
|---|---|
| [single_object](single_object.md) | a datum with its schema's fingerprint before it (static) |
| [split_single_object](split_single_object.md) | a single object's fingerprint and datum (static) |
| [can_read](can_read.md) | whether a reader's schema reads a writer's (static) |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    user ann{"Ann", 7, "ann@example.com"};
    auto bytes = encoding::avro::encode(ann, schema);
    println("{} bytes: {}", bytes.size(), encoding::avro::to_json_text(bytes, schema).value());
    auto back = encoding::avro::decode<user>(bytes, schema).value();
    println("{} {} {}", back.name, back.id, *back.email);
}
```

Output:

```text
22 bytes: {"name":"Ann","id":7,"email":{"string":"ann@example.com"}}
Ann 7 ann@example.com
```

## See also

- [avro_schema](../avro_schema/README.md), [avro_options](../avro_options.md)
- [office::avro_file_writer](../../office/avro_file_writer/README.md): container files
- [sgcl::encoding](../README.md)
