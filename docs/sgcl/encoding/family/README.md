[sgcl](../../README.md) › [encoding](../README.md) › family

# sgcl::encoding::family

```cpp
#include <sgcl/encoding/family.h>   // namespace sgcl::encoding::family; or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct binary_text;    // encode(data), encode(text), decode(text), encoder_to(writer), decoder_from(reader)
    struct document;       // value_kind(), as_string(), size(), operator[], contains(key), elements();
                           // implies sgcl::family::text
    struct file_format;    // static load(path), async_load(path); save(path), async_save(path)
    struct token_reader;   // next(), async_next(), last_error()
    struct token_writer;   // flush(), async_flush()
    struct builder;        // push_back(element), set(name, value), build()
}
```

The families of encoding say which classes of the module do the same thing in different formats: the codecs of
bytes as text, the values of a tree format, the values kept in a file of their format, the readers and the writers of a text a token or a record
at a time, and the builders of a node. A **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)): its tag is an empty type in `sgcl::encoding::family`, and a
class says which families it belongs to in one line in its body:

`using families = sgcl::families<encoding::family::binary_text>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. One family implies another, of
core: [document](document.md) implies [sgcl::family::text](../../core/family/text.md), a document's text being its
`as_string()`; no other implies one, and none has a value: the six are **static**. A function over any member takes the
full class and calls the contract's members by name; the class's own method is the one that runs, a static call, and
nothing is made at the call. The members are the library's classes and the program's, and no function of the library
keeps "any codec" or "any reader" past a call.

A **provider**, `mixin::<name><D>` ([the mixins of encoding](../mixin/README.md)), is where a family's shared code
lives: [mixin::binary_text](../mixin/binary_text/README.md) is the whole of the radix codecs, base64 and base32,
[mixin::document_ops](../mixin/document_ops/README.md) gives every value of a tree format the questions of its kind
and its conversions over the class's `value_kind()` and `as_string()`, and [mixin::file_format](../mixin/file_format/README.md) gives a format
kept in a file its `load`, `save` and their tasks over the class's `parse` of a stream and `to_string()`. A class derives the providers it wants and keeps the
line that declares its families; a provider declares nothing. `token_reader`, `token_writer` and `builder` have no
provider: their members share the shape of a call and not a body. The streams of encoding are io's: the encoders of
the codecs and the dumper of hex declare `io::family::writer` and `io::family::closer`, the decoders
`io::family::reader` ([the families of io](../../io/family/README.md)).

The header declares one more name, [value_kind](../value_kind.md): the kind of a document's value in the names
every tree format shares, which [document](document.md) asks of its members; each format's `type()` gives its own
kinds.

## The rules

- **One line declares.** A class lists every family of encoding it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout, and costs nothing at run
  time.
- **The static form.** A function over any member takes the full class: a codec by
  `const req::declares<encoding::family::binary_text> auto&`, a document by
  `const req::declares<encoding::family::document> auto&`; a reader, a writer and a builder by
  `req::declares<encoding::family::token_reader> auto&` and the same for the others, since they change as they go;
  a format kept in a file as a template parameter,
  `template<class F> requires req::declares<F, encoding::family::file_format>`, since its `load` is static and is
  called before there is an object; the class by value in a task or where it keeps the object.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call, and the line and the
  contract cost nothing at run time.
- **A class of the program.** A class joins a family by the line and the contract's members; every function of the
  form above takes it then as it takes the library's. A type the program cannot change joins through one
  specialization of `sgcl::family_traits<T>` with its `families` line.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract (a codec
  derived from base64, a reader derived from `json::reader`) and is refused where it does not (a class derived from
  json, whose `load` gives a json).
- **A test** checks membership with `static_assert(req::declares<T, encoding::family::binary_text>)`, and its
  negation for a type outside the family: a class with the methods and no line, a class with the line and a member
  missing.

## Families

The tags of encoding, each with its page: the contract as a table, the provider, the members, and the form a
function and a test take.

| Family | Header | Description |
|---|---|---|
| [binary_text](binary_text.md) | `family.h` | bytes as text and back, whole and as streams: `base64`, `base32`, `hex`, `ascii85`, `quoted_printable`; the provider `mixin::binary_text` of the radix codecs |
| [builder](builder.md) | `family.h` | a node made a part at a time: `json::builder`, `xml::builder` |
| [document](document.md) | `family.h` | a value of a tree format, its kind, its text and its members: `json`, `toml`, `yaml`, `cbor`, `plist`; implies `sgcl::family::text`; the provider `mixin::document_ops` |
| [file_format](file_format.md) | `family.h` | a value kept in a file of its format, `load`, `save` and their tasks: ten formats; the provider `mixin::file_format` |
| [token_reader](token_reader.md) | `family.h` | a text read a token or a record at a time: `json::reader`, `xml::reader`, `csv::reader` |
| [token_writer](token_writer.md) | `family.h` | a text written a piece at a time over a writer, `flush`: `json::writer`, `xml::writer`, `csv::writer` |

## What each class declares

| Class | Declares |
|---|---|
| [ascii85](../ascii85/README.md), [base32](../base32/README.md), [base64](../base64/README.md), [hex](../hex/README.md), [quoted_printable](../quoted_printable/README.md) | `binary_text` |
| [cbor](../cbor/README.md) | `document` |
| [csv::reader](../csv-reader/README.md), [json::reader](../json-reader/README.md), [xml::reader](../xml-reader/README.md) | `token_reader` |
| [csv::writer](../csv-writer/README.md), [json::writer](../json-writer/README.md), [xml::writer](../xml-writer/README.md) | `token_writer` |
| [dotenv](../dotenv/README.md), [email](../email/README.md), [icalendar](../icalendar/README.md), [ini](../ini/README.md), [vcard](../vcard/README.md), [xml](../xml/README.md) | `file_format` |
| [json](../json/README.md), [plist](../plist/README.md), [toml](../toml/README.md), [yaml](../yaml/README.md) | `document`, `file_format` |
| [json::builder](../json-builder/README.md), [xml::builder](../xml-builder/README.md) | `builder` |

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of encoding](../mixin/README.md): the providers
- [value_kind](../value_kind.md): the kind of a document's value
- [the families of io](../../io/family/README.md): the streams of the codecs
- `tests/encoding/families.cpp`: every member, the families both ways, every operation through the family's form
