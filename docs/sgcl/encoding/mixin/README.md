[sgcl](../../README.md) › [encoding](../README.md) › mixin

# sgcl::encoding::mixin

```cpp
#include <sgcl/encoding/mixin/binary_text.h>   // namespace sgcl::encoding::mixin; or <sgcl/encoding.h>
#include <sgcl/encoding/mixin/document_ops.h>  // namespace sgcl::encoding::mixin; or <sgcl/encoding.h>
#include <sgcl/encoding/mixin/file_format.h>   // namespace sgcl::encoding::mixin; or <sgcl/encoding.h>
```

The classes of encoding that do the same thing in different formats form families
([the families of encoding](../family/README.md)): the codecs of bytes as text, the values kept in a file of their
format, the readers and the writers of a text a token at a time, the builders of a node. A **mixin** of encoding is
a **provider**: a base class a member names itself as the argument of
(`class base64 : public mixin::binary_text<base64>`), which carries what the members share, once — the whole of a
radix codec for base64 and base32, the file's `load` and `save` and their tasks for every format kept in a file,
the conversions of a value of a tree format. It is the pattern of the [mixins of core](../../core/mixin/README.md),
of [io](../../io/mixin/README.md) and of [net](../../net/mixin/README.md): a flat CRTP base, no virtual method, no
state.

A provider declares nothing: the class lists its families in its own line,
`using families = sgcl::families<encoding::family::binary_text>;`, and that line, with the contract, is what a
function asks for ([req::declares](../../core/req/declares.md)). The families whose members share the shape of a
call and not a body — [token_reader](../family/token_reader.md), [token_writer](../family/token_writer.md) and
[builder](../family/builder.md) — have no provider: membership is the line alone. Of the members of
[binary_text](../family/binary_text.md), hex, ascii85 and quoted_printable derive nothing: their forms are their own.
[document_ops](document_ops/README.md) gives the values of json, toml, yaml, cbor and plist, the members of
[document](../family/document.md), and the token of a JSON reader, which declares nothing, the questions of their
kind and their conversions.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [binary_text](binary_text/README.md) the radix the class holds,
  [document_ops](document_ops/README.md) the class's `value_kind()` and `as_string()`,
  [file_format](file_format/README.md) the class's `parse(const io::reader&)` and `to_string()`. A member of a
  provider exists where `D` has what it calls (a condition on the method).
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name, and the forms that build on it then build on the class's: json's and xml's
  `save` end the text with a new line, an email is read whole under its limits and written with its options, a
  property list is read in either of its forms and written in the one asked; `async_save` of each runs that save.
  A class that declares a `load` or an `async_save` of other parameters too names the provider's beside them,
  `using file_format::load;`.
- **The forms are inline over the class's own work** and add only the work of their own kind: a codec's forms
  nothing beside the call, a load the open and close of the file, a save the write of the text, the forms for a
  task a copy into the task and a switch to the blocking pool and back, as each form's page says. A call through a
  provider is a static call.
- **An empty base.** A member keeps its size, its layout and its manners: a codec stays plain data, trivially
  copied, and a value is what it was, of the same size, copied or moved as before.
- **Nothing taken by value.** [binary_text](binary_text/README.md), [document_ops](document_ops/README.md) and
  [file_format](file_format/README.md) have their default constructor public and their copy constructor and
  assignment protected, so that a provider is never copied apart from its class.
- The library writes the bases one per line, in alphabetical order of the provider's name.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [binary_text](binary_text/README.md) | `sgcl/encoding/mixin/binary_text.h` | the whole of a radix codec over the radix the class holds: `encode`, `decode`, the buffers of the caller's, the sizes, the variants, the streams; `base64`, `base32`; the provider of [family::binary_text](../family/binary_text.md) |
| [document_ops](document_ops/README.md) | `sgcl/encoding/mixin/document_ops.h` | a value of a tree format: the questions of its kind, the conversions, each an `optional` and with a fallback, and `empty`, once; `json`, `toml`, `yaml`, `cbor`, `plist`, `json::token`; the provider of [family::document](../family/document.md) |
| [file_format](file_format/README.md) | `sgcl/encoding/mixin/file_format.h` | a value kept in a file of its format: `load`, `save`, `async_load`, `async_save` over `parse` and `to_string`; the ten formats of [file_format](../family/file_format.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [base32](../base32/README.md) | binary_text | every form: `encode`, `decode`, `encode_to`, `decode_to`, the sizes, `without_padding`, `lenient`, `padded`, `is_lenient`, `encoder_to`, `decoder_from` |
| [base64](../base64/README.md) | binary_text | every form, as base32 |
| [cbor](../cbor/README.md) | document_ops | `is_bool`, `is_int`, `is_uint`, `is_double`, `is_string`; `as_bool`, `as_int`, `as_uint`, `as_double`, each an `optional` and with a fallback; `empty` |
| [dotenv](../dotenv/README.md) | file_format | `load`, `save`, `async_load`, `async_save` |
| [email](../email/README.md) | file_format | `async_load`, `async_save`; its own `load` and `save` |
| [icalendar](../icalendar/README.md) | file_format | `load`, `save`, `async_load`, `async_save` |
| [ini](../ini/README.md) | file_format | `load`, `save`, `async_load`, `async_save` |
| [json](../json/README.md) | document_ops, file_format | the conversions as cbor, its own `is_string`; `load`, `async_load`, `async_save`; its own `save` |
| [json::token](../json-token/README.md) | document_ops | the conversions as cbor, without `empty` |
| [plist](../plist/README.md) | document_ops, file_format | the conversions as cbor; `async_load`, `async_save`; its own `load` and `save` |
| [toml](../toml/README.md) | document_ops, file_format | the conversions as cbor, its own `is_string`; `load`, `save`, `async_load`, `async_save` |
| [vcard](../vcard/README.md) | file_format | `load`, `save`, `async_load`, `async_save` |
| [xml](../xml/README.md) | file_format | `load`, `async_load`, `async_save`; its own `save` |
| [yaml](../yaml/README.md) | document_ops, file_format | the conversions as cbor, its own `is_string`; `load`, `save`, `async_load`, `async_save` |

## See also

- [the families of encoding](../family/README.md): the contracts, and what each class declares
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [the mixins of io](../../io/mixin/README.md): the streams the codecs' encoders and decoders are
- [sgcl::encoding](../README.md)
- `tests/encoding/families.cpp`: every member, the families both ways, who derives which provider, the forms of
  every member against the RFC's vectors and what the classes wrote
