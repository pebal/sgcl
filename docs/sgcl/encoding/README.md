[sgcl](../README.md) › encoding

# sgcl::encoding

```cpp
#include <sgcl/encoding.h>   // namespace sgcl::encoding
```

What Go has in `encoding/...`: the formats data is written in when it leaves a program and read in when it comes
back. ASN.1's BER and DER, [asn1](asn1/README.md) (one element, read and written, what certificates, CMS and
LDAP are made of); [cbor](cbor/README.md) (a CBOR value, immutable, as JSON's is) and [msgpack](msgpack/README.md),
which reads and writes the same value; [yaml](yaml/README.md) (YAML 1.2, a node as JSON's value is); [toml](toml/README.md) (TOML 1.0, its dates and times through sgcl::time); [ini](ini/README.md) and [dotenv](dotenv/README.md) (configuration as configparser and docker compose read it); [icalendar](icalendar/README.md) with [recurrence](recurrence/README.md) and [vcard](vcard/README.md) (calendars and contacts, their lines [content_line](content_line/README.md)s); [json_schema](json_schema/README.md) (JSON Schema 2020-12, compiled once, validating with the places of every failure); [xml_schema](xml_schema/README.md) (XML Schema 1.0, compiled once, a tree, a text or a stream validated); [avro](avro/README.md) with [avro_schema](avro_schema/README.md) (Apache Avro's data format: a datum in the binary and the JSON encodings, schema resolution; the container files are [office](../office/README.md)'s); the byte codecs — [base64](base64/README.md), [base32](base32/README.md), [hex](hex/README.md), [ascii85](ascii85/README.md),
[pem](pem/README.md), [quoted_printable](quoted_printable/README.md), [uuid](uuid/README.md) and the binary numbers ([big_endian](big_endian/README.md), [little_endian](little_endian/README.md),
[varint](varint/README.md)) — [json](json/README.md) (an immutable value, a reader of tokens and values, a writer),
[csv](csv/README.md) (a reader, its rows, a writer), [xml](xml/README.md) (a tree that never changes, a reader of tokens, a
writer), and a program's own types read and written by their fields — the description `describe` gives
([field_list](../core/field_list/README.md)), or a view of core's ([mapper_view](../core/mapper_view/README.md),
[mapper](../core/mapper/README.md)) given beside the value —, which JSON, CSV, XML, protobuf and CBOR read and
write alike; and a mail message with its MIME structure, [email](email/README.md), built,
written and parsed; media types, [mime](mime/README.md) (Go's `mime` and `http.DetectContentType`), and
[data_url](data_url/README.md); and the Compound File Binary format of Office's binary files and of its encrypted
documents, [compound_file](compound_file/README.md), read and [written](compound_file_writer/README.md). The module depends on [core](../core/README.md), [txt](../txt/README.md) (the
character encodings an XML declaration and a mail's charset name, IDNA for a mail's domain), [time](../time/README.md) (a mail's date, ASN.1's times), [math](../math/README.md) (ASN.1's INTEGER of any size), [async](../async/README.md) and [io](../io/README.md) (a codec is a
stream as well as a function); the index of the whole interface is [the modules](../README.md).

The module is the namespace `sgcl::encoding`, as every module but core is a namespace of its own. Inside it every
format is one type named as the format is named, and everything that belongs to a format is a member of it:
`encoding::base64::standard`, `encoding::base64::encoder`, `encoding::pem::parse`, `encoding::json::reader`.
`encoding::base64::standard.encode(b)` reads as Go's `base64.StdEncoding.EncodeToString(b)`. A codec that has
something to choose — an alphabet, the padding, strict or lenient — is a value with `encode` and `decode` as its
methods, and the choices Go names are constants of it (`encoding::base64::url`, `encoding::base32::hex`); a codec
with nothing to choose (`hex`, `ascii85`, `varint`) has the same methods as static ones. So every codec is used
the same way, and a codec of one's own — base64 with the alphabet of `crypt(3)` — is one line.

A reading refuses what it cannot tell apart, and says where. Nothing in the module throws on its input: a function
that reads a whole text returns an [expected](../core/expected/README.md)`<T, encoding::error>`, a stream that reads one
fails its read with an `io::error` and keeps the [error](error/README.md) for the asking. One type of error serves every
format, with the code, the byte of the input it was found at, the line and the column where the format has lines,
and the path inside the structure where it has one.

## The rules

1. **One error type, under every format's name.** The errors of the module are [error](error/README.md) and
   [errc](errc.md), and each format names the same type `error` (`encoding::base64::error`,
   `encoding::pem::error`, `encoding::json::error`). The offset is where the input stops being the start of
   something valid, so base64's `QQ=x` fails at the `x` and a cut text at its end; `message()` reads
   `offset 17: invalid character '*'` or `3:10: END B does not match BEGIN A`. The line and the column are counted
   from the text after the fact, when something failed: a reading that succeeds never counts a line ending. The
   error declares [family::error](../core/family/error.md), the family of the library's errors (`const req::declares<family::error> auto&`).
2. **What throws is a mistake in the program, not in its input:** an alphabet with a repeated character
   (`invalid_argument`, an error at compile time in a constant), a caller's buffer smaller than the size the codec
   asked for (`length_error`), a PEM type that is not a label, a name that is not one of XML, a CSV separator that
   cannot be one (`invalid_argument`), an element pushed into a JSON builder of an object or a member set in one of an
   array (`logic_error`), a field of a CSV row asked by `at` past the row's end (`out_of_range`), an operation on an
   empty reader or writer of json, csv or xml (`logic_error`). A text the program itself writes may be constructed and
   throws [bad_expected_access](../core/bad_expected_access/README.md) when it is wrong; a text from outside is parsed.
   A result longer than a [string](../core/string/README.md) holds (4 GiB) is `length_error`. Each page's Exceptions
   say which.
3. **Strict by default.** base64 and base32 refuse a character outside the alphabet, a line ending included
   (RFC 4648 section 3.3), and bits past the data in the last character (section 3.5), which would let two
   different texts decode to the same bytes — what a signature, a key or a token must not allow. `lenient()` takes
   both, for MIME and the encoders that wrap their lines; it is Go's default, so a text Go reads, `lenient()`
   reads. PEM decodes its base64 strictly too. An ascii85 group worth more than 32 bits is refused where Go takes
   it modulo 2^32. XML is read strictly always, with no DTD.
4. **Where the module and Go differ in what they accept,** it is written on the codec's page and held to in the
   tests by name: a line ending in a strict decoding, bits past the data, what follows base32's padding, the byte
   `0xFF` that Go's base32 without padding takes for padding, an ascii85 group past 32 bits, a tenth varint byte
   with its high bit set, bits past the data in a PEM block, a malformed PEM block.
5. **Memory.** A codec is plain data — the characters of its alphabet and a table back — and holds no tracked
   pointer, so the constants are constants and a codec lives anywhere. What a codec returns is the library's: a
   [string](../core/string/README.md) for text and a [vector](../core/vector/README.md)`<byte>` for bytes; the input is a
   `span<const byte>` (a vector, an array, a slice of either, a raw buffer) or a text, a
   [string_view](../core/aliases.md) read where it lies (a string or a piece of one, a `std::string`, a literal), and a
   text never reaches the bytes form, nor bytes the text form. `encode_to` and `decode_to` write into the caller's
   buffer (a `span<char>`, a `span<byte>`) and allocate nothing. A stream codec is a handle, one tracked word to
   a managed object holding its block, 8 KB of `array<byte, N>` as io's buffers are, and the stream under it; it
   lives where a `tracked_ptr` may ([the rules of core](../core/README.md#the-rules), 1). The readers and the writers
   of a text a piece at a time ([json::reader](json-reader/README.md), [csv::reader](csv-reader/README.md),
   [xml::reader](xml-reader/README.md) and their writers) are handles too, one tracked word to a managed state
   holding the position, the block and the first error, or the text gathered: a copy is the same reader or writer,
   a default-constructed one is empty and throws `logic_error` at every operation but `operator bool` and `==`, and
   a task of one holds the state, so `r.async_next().wait()` is right wherever `r` lies. A [json](json/README.md)
   and an [xml](xml/README.md) node hold tracked words too, and live there as well. A text a function only reads —
   in the documents, what the parses of json, xml, yaml, toml, ini, csv, dotenv, plist, json_schema and xml_schema
   read, the text key of a lookup in json, yaml, toml, cbor, plist, ini, dotenv and a csv row, the name of an xml
   attribute or child, the text xml's writer writes; in the other formats, what the codecs encode and decode, the
   parses of pem, uuid, mime, data_url, email and its addresses, content_line, icalendar, vcard and recurrence, the
   text `mime::sniff` sniffs, the name a lookup takes in an email and its parts, mime, content_line, icalendar and
   vcard, the path of a load or a save and of a compound file's entry — comes as a
   [string_view](../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   literal, a `char*` or a `const char*` up to its NUL, a null `char*` being no text there, as for
   `std::string_view`, so a pointer that may be null is given as `string(p)`, which reads it as empty. The literal
   `nullptr` does not compile as the key of a lookup by name: in json (`operator[]`, `contains`, `erase` and the
   paths), toml, plist, ini, dotenv, a csv row, xml and its tokens, mime, email and its parts, content_line,
   icalendar, vcard, and a compound file's path. A literal `0`, which is no `nullptr`, is the index where a lookup
   has one (`operator[]`) and elsewhere still converts to the view, as it does to a `std::string_view`, which then
   reads address 0: the program's error. cbor and yaml keep `nullptr` as their null key. What
   a function keeps (a value it sets, a header's value, a subject, a parameter's value, a reader's text, a fallback
   it returns) comes as a `const string&`, and a value of a document, which has no view, gives its `.as_string()` at
   the call.
6. **A program's own types** are read and written through one description, a method
   `void describe(field_list& f)` that names each field ([field_list](../core/field_list/README.md)): `json::parse<T>`,
   `json::stringify`, `csv::reader::read<T>`, `xml::parse<T>` and the rest take any type that has one, and so does
   [slog](../slog/README.md) when it writes a value of the program's. Go's struct
   tags are that description; Go's `encoding/gob`, a serialization of object graphs, is
   [cbor::encode](cbor/encode.md) and [decode](cbor/decode.md), which keep shared objects and cycles, and
   [protobuf](protobuf/README.md) reads the same description by the fields' numbers. Every one of them also takes a
   view of core beside the value — `json::stringify(u, public_view)`, `json::parse(text, form)` — a
   [mapper_view](../core/mapper_view/README.md) to write by and a [mapper](../core/mapper/README.md) to read by, which
   apply to every value of their type the call reaches. ASN.1 is positional and tagged, not named: its elements are
   walked ([asn1](asn1/README.md)), not described.
7. **Its own implementation, tested against Go.** The byte codecs are tested in `tests/encoding` against Go's
   packages as the oracle (`tools/encoding_oracle.go` writes `tests/encoding/encoding_tests.h`): the vectors of
   RFC 4648 section 10; every length of input from 0 to 300 through the ten codecs; every byte from 0 to 255 at
   every position of a valid text of each codec, accepted or refused and where; varints both ways and every way a
   read can fail; blocks Go writes and texts Go reads for PEM, and the fourteen examples of RFC 7468 itself. The
   streams are fed and read in pieces of 1, 2, 3 and 7 bytes and must come out as the whole text does; the sizes
   are held at the edge of `size_t`. JSON (`tests/encoding/json_*.cpp`) is tested against Go's v2
   (`tools/json_oracle.go`): a million doubles and a million floats written, half a million literals read both
   ways, every file of JSONTestSuite decided as v2 decides it with its tokens and its value written back; the
   reader fed 1, 2, 3 and 7 bytes at a time; differential fuzzing against Go (`tools/json_fuzz.go`, run with
   `SGCL_JSON_FUZZ`). Typed JSON is held to Go's `Marshal` of the same structure; JSON's files, `load` and
   `save`, are tested in `tests/encoding/files.cpp`. CSV (`tests/encoding/csv.cpp`) is
   tested against Go's `encoding/csv` (`tools/csv_oracle.go`): named texts with their fields' places and errors, a
   hundred thousand random texts, whole and in pieces, and the text Go's writer writes. XML is tested against the
   W3C XML Conformance Test Suite (read from `~/Programming/oracles/xmlconf` when it is there; every test decided
   otherwise by design is named with its reason) and against Go's `encoding/xml` (`tools/xml_oracle.go` writes
   `tests/encoding/xml_go_tests.h`): the tokens of the suite's documents and of named ones, and, with `-fuzz`, of
   mutated ones; a stream in pieces of every small size gives what the whole document gives, errors and their
   places included; the attacks (billion laughs, XXE, the quadratic blowup), the limits, and a token fed a byte at
   a time read in linear time. ASN.1 (`tests/encoding/asn1.cpp`) is tested against Go's `encoding/asn1`
   (`tools/asn1_oracle.go` writes `tests/encoding/asn1_tests.h`): the DER Go writes of every value, the trees Go
   reads of named inputs at the edge of every rule of X.690 and of 1500 random structures, each difference named
   with its reason; and against OpenSSL: a CMS it streams in BER is read and written as the DER `openssl cms
   -cmsout` writes of it, byte for byte.
8. **Families.** Types that do the same thing in different formats form families
   ([the families of encoding](family/README.md)): a class declares its families in one line,
   `using families = sgcl::families<encoding::family::binary_text>;`, and a function over any member takes the full
   class, `const req::declares<encoding::family::binary_text> auto&` for a codec, a reference it may change for a
   reader, a writer or a builder, a template parameter for a format kept in a file; membership is nominal, a type
   with the methods and no line is refused. The six are the codecs of bytes as text
   (`binary_text`), the values of a tree format (`document`: json, toml, yaml, cbor, plist), the formats kept in a
   file (`file_format`), the readers and the writers of a text a piece at a time (`token_reader`, `token_writer`)
   and the builders of a node (`builder`); `document` implies core's `text`, so a document passes wherever text is
   kept. Where the members share code, a provider in `sgcl/encoding/mixin/` carries it once
   ([the mixins](mixin/README.md)): the whole of a radix codec for base64 and base32, `load`, `save` and their tasks
   for every format kept in a file, and the questions and conversions of a document's value — the question of its
   kind, `is_int()` (a string `"8080"` is no int), the value where a conversion exists, `as_int()`, an `optional`
   (`"8080"` gives 8080, `1.5` gives 1), and the value or a fallback, `as_int(80)`. A call through a family or a provider is a static call and costs what the class's own method
   costs. `sgcl/encoding.h` brings the families (`sgcl/encoding/family.h`) and the providers. The encoders of
   base64, base32, hex, ascii85 and quoted_printable and the dumper of hex are members of io's family of the streams
   that close, [io::family::closer](../io/family/closer.md), beside `io::family::writer`; the decoders declare
   `io::family::reader` ([the families of io](../io/family/README.md)).

## Functions

| Function | Header | Description |
|---|---|---|
| [clone](clone.md) | `graph.h` | a deep copy of a described value, shared objects shared and cycles kept |
| [debug_string](debug_string.md) | `graph.h` | a described value in one line, shared objects marked `#1=` and `#1#` |
| [deep_equal](deep_equal.md) | `graph.h` | two described values the same through every pointer, cycles included |
| [deep_hash](deep_hash.md) | `graph.h` | a hash of a described value through every pointer |
| [diff_fields](diff_fields.md) | `graph.h` | the changes between two described values, each by its path |
| [encoding_category](encoding_category.md) | `error.h` | the `std::error_category` of the module's codes, named `"encoding"` |
| [make_error_code](make_error_code.md) | `error.h` | the `error_code` of an [errc](errc.md), found by the standard library through its namespace |
| [validate](validate.md) | `graph.h` | every constraint of a described value checked, each failure by its path |

## Classes

| Class | Header | Description |
|---|---|---|
| [ascii85](ascii85/README.md) | `ascii85.h` | Ascii85 as `btoa` writes it and Go reads it, four bytes as five characters, `z` for four zeros: `encode`, `decode`, the streams; a group past 32 bits refused |
| [ascii85::decoder](ascii85-decoder/README.md) | `ascii85.h` | a reader of the bytes another reader's Ascii85 decodes to |
| [ascii85::encoder](ascii85-encoder/README.md) | `ascii85.h` | a writer that writes the Ascii85 of what it is given to another writer |
| [asn1](asn1/README.md) | `asn1.h` | one element of ASN.1's BER or DER (X.690), immutable, read and written: `parse`, `read` of a stream, the elements by `[]`, the values by `as_*`, `sequence`, `integer` and the rest, `bytes()` its DER |
| [asn1::bits](asn1-bits/README.md) | `asn1.h` | a BIT STRING read: its bytes and how many bits of them |
| [asn1::oid](asn1-oid/README.md) | `asn1.h` | an OBJECT IDENTIFIER, a plain value of 64 bytes: a literal checked at compile time, `parse`, the arcs, the order arc by arc |
| [asn1::options](asn1-options.md) | `asn1.h` | what a parse accepts: BER, the depth, the size of an element of a stream (`asn1::der`, `asn1::ber`) |
| [avro](avro/README.md) | `avro.h` | a datum of Apache Avro 1.12: the binary and the JSON encodings, a program's types or json, schema resolution, single objects |
| [avro_options](avro_options.md) | `avro.h` | what a decoding of Avro accepts: the depth, an array's items, a value's bytes |
| [avro_schema](avro_schema/README.md) | `avro.h` | an Avro schema, parsed or made of a type: its Parsing Canonical Form and CRC-64-AVRO fingerprint |
| [base32](base32/README.md) | `base32.h` | base32 of RFC 4648, five bytes as eight characters: `standard`, `hex`, an alphabet of one's own, strict or `lenient()`, the members of base64 |
| [base32::decoder](base32-decoder/README.md) | `base32.h` | a reader of the bytes another reader's base32 decodes to |
| [base32::encoder](base32-encoder/README.md) | `base32.h` | a writer that writes the base32 of what it is given to another writer |
| [base64](base64/README.md) | `base64.h` | base64 of RFC 4648, three bytes as four characters: `standard`, `url`, `raw_standard`, `raw_url`, an alphabet of one's own, strict or `lenient()`; `encode`, `decode`, into the caller's buffer, as streams |
| [base64::decoder](base64-decoder/README.md) | `base64.h` | a reader of the bytes another reader's base64 decodes to |
| [base64::encoder](base64-encoder/README.md) | `base64.h` | a writer that writes the base64 of what it is given to another writer |
| [big_endian](big_endian/README.md) | `binary.h` | numbers of 16, 32 and 64 bits read, written and appended most significant byte first, Go's `binary.BigEndian` |
| [cbor](cbor/README.md) | `cbor.h` | one CBOR value of RFC 8949, immutable, as `json` is one JSON value: `parse`, `to_bytes` (preferred or deterministic), the diagnostic notation, tags (times, bignums, decimal fractions), JSON both ways; MessagePack's value too; a program's object graph (`encode`, `decode`: shared objects once, cycles kept) |
| [cbor::member](cbor-member.md) | `cbor.h` | a key of any kind and its value, what a map holds |
| [cbor::options](cbor-options.md) | `cbor.h` | what a parse of CBOR or MessagePack accepts: the depth, duplicate keys, invalid UTF-8 |
| [cbor::style](cbor-style.md) | `cbor.h` | how a value is written: the preferred serialization or the deterministic one (`cbor::preferred`, `cbor::deterministic`) |
| [compound_file](compound_file/README.md) | `compound_file.h` | a Compound File Binary file ("OLE2", MS-CFB, versions 3 and 4) read: its storages and streams by path, a stream whole or as a reader; `read`, `open`, `load` |
| [compound_file::entry](compound_file-entry.md) | `compound_file.h` | a storage or a stream: its path, whether a storage, a stream's size |
| [compound_file_limits](compound_file_limits.md) | `compound_file.h` | what a reading of a compound file accepts: a stream read whole, the entries |
| [compound_file_writer](compound_file_writer/README.md) | `compound_file.h` | a compound file (version 3) built in memory and written once, its streams taken over |
| [content_line](content_line/README.md) | `content_line.h` | one line of iCalendar and vCard: a name, parameters and a value as written; TEXT, lists, DATE, DATE-TIME, DURATION, UTC-OFFSET and RRULE read; folded when written |
| [content_line::parameter](content_line-parameter.md) | `content_line.h` | a parameter's name and values |
| [csv](csv/README.md) | `csv.h` | CSV of RFC 4180 as Go reads and writes it: the reader, its rows, the writer, a text or a file of a program's records in one call |
| [csv::options](csv-options.md) | `csv.h` | the settings of a reader and a writer: the separator, comments, lazy quotes, leading spaces, the same count of fields, the bound of a record |
| [csv::reader](csv-reader/README.md) | `csv.h` | the records of a text or a stream one at a time, the header, a program's types by their fields |
| [csv::row](csv-row/README.md) | `csv.h` | one record: its fields by index and by the header's name, the line and the place of each field |
| [csv::writer](csv-writer/README.md) | `csv.h` | records into a stream, quoted where they need it, `\n` or `\r\n` |
| [data_url](data_url/README.md) | `mime.h` | a data: URL of RFC 2397, read as WHATWG Fetch reads it: its media type and its bytes, `parse`, `to_string` in base64 |
| [dotenv](dotenv/README.md) | `dotenv.h` | the entries of a `.env` file as docker compose, python-dotenv and godotenv read them: quotes, escapes, `${NAME:-default}` expansion, `load`, typed lookups, `apply` to the process environment |
| [dotenv::member](dotenv-member.md) | `dotenv.h` | a key and its value |
| [dotenv::options](dotenv-options.md) | `dotenv.h` | what a parse does: expansion, the environment, the size of the values and of the text |
| [email](email/README.md) | `email.h` | a mail message (RFC 5322) with its MIME structure (RFC 2045–2049): built in one line, text, HTML, attachments, inline parts, encoded words and RFC 2231 names, written and parsed, the text, the HTML and the attachments taken out |
| [email::address](email-address/README.md) | `email.h` | an address of mail: a display name and an addr-spec, parsed with the obsolete forms, written quoted or as encoded words |
| [email::fields](email-fields.md) | `email.h` | the parts of a message by name — the sender, the lists of recipients, the subject, the text and the HTML — for the constructor, with designated initializers or field by field |
| [email::limits](email-limits.md) | `email.h` | what a parse takes: the bytes of a head, the nesting, the parts |
| [email::part](email-part/README.md) | `email.h` | a part of a message's MIME tree: its head, its content, its parts, the message it holds |
| [email::write_options](email-write_options.md) | `email.h` | how a message is written: 8bit, UTF-8 in the head, the Bcc |
| [error](error/README.md) | `error.h` | why an input is not what its format says, the same type for every format: the code, the offset, the line and the column, the path, the error of a stream, `message()` |
| [field_change](field_change.md) | `graph.h` | a change diff_fields found: its path, the value before and after |
| [hex](hex/README.md) | `hex.h` | hexadecimal, two characters a byte: `encode`, `encode_upper`, `decode` of either case, `dump` as `hexdump -C`, the streams |
| [hex::decoder](hex-decoder/README.md) | `hex.h` | a reader of the bytes another reader's hexadecimal decodes to |
| [hex::dumper](hex-dumper/README.md) | `hex.h` | a writer that writes the dump of what it is given to another writer, Go's `hex.Dumper` |
| [hex::encoder](hex-encoder/README.md) | `hex.h` | a writer that writes the hexadecimal of what it is given to another writer |
| [icalendar](icalendar/README.md) | `icalendar.h` | one component of iCalendar (RFC 5545), VCALENDAR to VALARM: `parse`, `load`, properties and components, times read with the calendar's VTIMEZONEs, `occurrences` of RRULE, RDATE and EXDATE, `to_string` |
| [icalendar::options](icalendar-options.md) | `icalendar.h` | what a parse accepts: the depth, the size |
| [ini](ini/README.md) | `ini.h` | the sections of an INI file as Python's configparser reads them (strict, no interpolation, keys in their case): continuation lines, `load`, `get` by section and key, typed lookups, `set`, `to_string` |
| [ini::member](ini-member.md) | `ini.h` | a key and its value in a section |
| [ini::options](ini-options.md) | `ini.h` | what a parse accepts: duplicates, a key without a value, the size of the text |
| [ini::section](ini-section.md) | `ini.h` | a section's name and its entries |
| [json](json/README.md) | `json.h` | one JSON value, immutable: `parse`, `to_string`, the lookups, `set`, `erase`, `push_back`, JSON Pointer, JSON Patch and Merge Patch, `==` and `hash`; a program's types (`parse<T>`, `stringify`, `as<T>`), files (`load`, `save`) |
| [json::builder](json-builder/README.md) | `json.h` | an array or an object made a member at a time, without a copy per step |
| [json::member](json-member.md) | `json.h` | a key and its value, what an object holds |
| [json::options](json-options.md) | `json.h` | what a reading accepts: the depth, duplicate keys, invalid UTF-8, numbers kept as text, unknown fields, the size of a token, comments and trailing commas (JSONC), JSON5 |
| [json::reader](json-reader/README.md) | `json.h` | JSON a token or a value at a time, from a text or a stream: `next`, `more`, `read`, `skip` |
| [json::style](json-style.md) | `json.h` | how a value is written: compact, or indented (`json::compact`, `json::pretty`) |
| [json::token](json-token/README.md) | `json.h` | a token of the reader: its kind and its text |
| [json::writer](json-writer/README.md) | `json.h` | JSON into a stream, a token or a value at a time, its structure checked |
| [json_path](json_path/README.md) | `json_path.h` | a JSONPath query of RFC 9535, compiled once: names, wildcards, indexes, slices, filters with the five functions (match and search over I-Regexp), descendants; `select`, `nodes` with their normalized paths |
| [json_path::node](json_path-node.md) | `json_path.h` | a value selected and its normalized path |
| [json_path::options](json_path-options.md) | `json_path.h` | the bound of a run: the nodes it may visit or select |
| [json_schema](json_schema/README.md) | `json_schema.h` | a JSON Schema of draft 2020-12, compiled once: `$ref`, `$dynamicRef`, anchors and resources resolved, every keyword, `valid` and `validate` with the instance and schema locations of each failure, formats as assertions on request |
| [json_schema::options](json_schema-options.md) | `json_schema.h` | what compile and the validations do: formats as assertions, the depth, the work budget, the violations held |
| [json_schema::violation](json_schema-violation.md) | `json_schema.h` | a failed keyword: where in the value, in the schema, why, and its code |
| [little_endian](little_endian/README.md) | `binary.h` | numbers of 16, 32 and 64 bits read, written and appended least significant byte first, Go's `binary.LittleEndian` |
| [mime](mime/README.md) | `mime.h` | a media type of RFC 2045 and RFC 2231, immutable: `parse`, the parameters, `to_string`; the type of a file by its extension and back, the type of bytes by WHATWG MIME Sniffing, `essence_of` a header |
| [mime::parameter](mime-parameter.md) | `mime.h` | a parameter's name and value |
| [msgpack](msgpack/README.md) | `msgpack.h` | MessagePack read into and written from a `cbor` value: every format, the shortest written, the extension types, the timestamp |
| [pem](pem/README.md) | `pem.h` | a block of RFC 7468, its type, headers and bytes: `parse`, `parse_all`, `to_string` |
| [plist](plist/README.md) | `plist.h` | an Apple property list, immutable, in XML and binary (`bplist00`): dictionaries, arrays, strings, integers, reals, booleans, dates, data, UIDs; `parse`, `load`, `save`, `to_xml`, `to_binary` |
| [plist::member](plist-member.md) | `plist.h` | a key and its value, what a dictionary holds |
| [protobuf](protobuf/README.md) | `protobuf.h` | Protocol Buffers over a program's types described with the numbers of their fields: the wire format of proto2 and proto3 (`encode`, `decode`, `merge`, packed, maps, oneofs, unknown fields kept) and proto3's JSON; `tools/sgcl_protoc.py` writes the types of `.proto` files |
| [protobuf::options](protobuf-options.md) | `protobuf.h` | what a decoding accepts: the depth, UTF-8 |
| [quoted_printable](quoted_printable/README.md) | `quoted_printable.h` | quoted-printable of RFC 2045 §6.7: text and binary forms, strict or `lenient()`, `encode`, `decode`, the streams |
| [quoted_printable::decoder](quoted_printable-decoder/README.md) | `quoted_printable.h` | a reader of the bytes another reader's quoted-printable decodes to |
| [quoted_printable::encoder](quoted_printable-encoder/README.md) | `quoted_printable.h` | a writer that writes the quoted-printable of what it is given to another writer |
| [recurrence](recurrence/README.md) | `recurrence.h` | a recurrence rule of RFC 5545 (RRULE): `parse`, its parts, `to_string`, `occurrences` from a start in its zone |
| [recurrence::weekday_rule](recurrence-weekday_rule.md) | `recurrence.h` | a day of BYDAY: a weekday and which of them |
| [schema_attribute](schema_attribute.md) | `xml_schema.h` | an attribute of a type of the XML Schema model |
| [schema_element](schema_element.md) | `xml_schema.h` | a global element declaration of the XML Schema model |
| [schema_options](schema_options.md) | `xml_schema.h` | how an XML Schema set is compiled: the file tree, a catalog, the bounds |
| [schema_particle](schema_particle.md) | `xml_schema.h` | a content model of the XML Schema model: an element, a wildcard, a group, its occurrences |
| [schema_type](schema_type.md) | `xml_schema.h` | a type of the XML Schema model: its variety, base, content, attributes and facets |
| [schema_violation](schema_violation.md) | `xml_schema.h` | a problem a validation found: its line, column, path and message |
| [settings](settings/README.md) | `settings.h` | the settings of a program, typed: defaults, a file (JSON, YAML, TOML, INI), a .env, the environment, the command line, each over the one before, checked, published as snapshots and reloaded when the file changes |
| [settings::options](settings-options.md) | `settings.h` | the layers and the reloads |
| [toml](toml/README.md) | `toml.h` | one TOML 1.0 value, immutable: `parse` of every rule (dotted keys, the four strings, the bases, the four dates and times, tables and arrays of tables), the dates and times as `time::datetime`, `time::date` and a `duration`, `to_string` with its tables as headers, JSON both ways |
| [toml::member](toml-member.md) | `toml.h` | a key and its value, what a table holds |
| [toml::options](toml-options.md) | `toml.h` | what a parse accepts: the depth, the size of the text |
| [uuid](uuid/README.md) | `uuid.h` | a UUID of RFC 9562, sixteen bytes: `v4` random, `v7` of the time and in order, every version read (`version`, `variant`, `timestamp`), `parse` of the four forms, a literal checked at compile time |
| [validate_options](validate_options.md) | `xml_schema.h` | how an XML Schema validation goes: the violations gathered, an unknown root, the depth |
| [varint](varint/README.md) | `binary.h` | the variable-length integers of Go and protobuf, unsigned and zigzag-signed, from bytes and from a buffered reader |
| [vcard](vcard/README.md) | `vcard.h` | one vCard (RFC 6350 4.0, 3.0 read): `parse`, `parse_all` of an address book, `load`, properties with groups and parameters, `to_string` |
| [vcard::options](vcard-options.md) | `vcard.h` | what a parse accepts: the size |
| [xml](xml/README.md) | `xml.h` | a node of an XML tree that never changes: `parse`, the names, attributes, children and text, `set`, `erase`, `push_back`, `to_string`; a program's types; XML 1.0 fifth edition with namespaces, no DTD, UTF-16 and 27 single-byte encodings; XPath 1.0 (`select`), canonical XML (`canonical`) |
| [xml::attr](xml-attr.md) | `xml.h` | an attribute as the document writes it: its name, its value, its namespace |
| [xml::builder](xml-builder/README.md) | `xml.h` | an element made an attribute and a child at a time, without a copy per step |
| [xml::canonical_options](xml-canonical_options.md) | `xml.h` | what a canonicalization takes: Canonical XML 1.0 or 1.1 or Exclusive, the comments, InclusiveNamespaces, a subtree, the subtree left out |
| [xml::options](xml-options.md) | `xml.h` | what a reading accepts and keeps: the depth, the size of a token, comments and white space |
| [xml::reader](xml-reader/README.md) | `xml.h` | XML a token at a time, from a text or a stream: `next`, `peek`, `read`, `skip` |
| [xml::style](xml-style.md) | `xml.h` | how a node is written: on one line or indented, with or without the declaration (`xml::compact`, `xml::pretty`) |
| [xml::token](xml-token/README.md) | `xml.h` | a token of the reader: its kind, its names, attributes and text |
| [xml::writer](xml-writer/README.md) | `xml.h` | XML into a stream: `start`, `attribute`, `text`, `cdata`, `comment`, `instruction`, `end`, `node`, `flush` |
| [xml_schema](xml_schema/README.md) | `xml_schema.h` | a set of XML Schema 1.0 documents compiled once; a tree, a text or a stream validated with every violation's place; the model for tools |
| [xpath](xpath/README.md) | `xpath.h` | an XPath 1.0 expression, compiled once: the 13 axes, predicates, the core library of 27 functions, names by namespace through bound prefixes; `select`, `nodes`, the value as a string, a number, a boolean |
| [xpath::node](xpath-node.md) | `xpath.h` | a node of a result: its kind, the tree node, its name, its string-value |
| [xpath::options](xpath-options.md) | `xpath.h` | the bound of a run: the nodes it may visit and the predicates it may evaluate |
| [yaml](yaml/README.md) | `yaml.h` | one YAML 1.2 node, immutable: `parse` and `parse_all` of every construct (anchors shared, the billion laughs bounded), the core schema, an application's tags kept, `to_string` in block style, JSON both ways |
| [yaml::member](yaml-member.md) | `yaml.h` | a key of any kind and its value, what a mapping holds |
| [yaml::options](yaml-options.md) | `yaml.h` | what a parse accepts: the depth, the nodes through aliases, duplicate keys, the size of the text |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [asn1::tag_class](asn1-tag_class.md) | `asn1.h` | the class of a tag: universal, application, context-specific, private |
| [asn1::type](asn1-type.md) | `asn1.h` | the universal types of X.680 by the numbers of their tags |
| [cbor::kind](cbor-kind.md) | `cbor.h` | the kind of a CBOR value: null, undefined, boolean, integer, float, bytes, text, array, map, tag, simple, extension |
| [errc](errc.md) | `error.h` | the codes of every format's errors, in the category `encoding` |
| [json::kind](json-kind.md) | `json.h` | the kind of a JSON value: null, boolean, number, string, array, object |
| [json::token::kind](json-token-kind.md) | `json.h` | the kind of a token of the JSON reader, a key a kind of its own |
| [plist::format](plist-format.md) | `plist.h` | the XML form or the binary one |
| [plist::kind](plist-kind.md) | `plist.h` | the kind of a property list's value |
| [recurrence::frequency](recurrence-frequency.md) | `recurrence.h` | FREQ: secondly to yearly |
| [schema_particle::term](schema_particle-term.md) | `xml_schema.h` | what a particle is: an element, a sequence, a choice, all, a wildcard |
| [schema_type::variety](schema_type-variety.md) | `xml_schema.h` | a simple type, or a complex type of simple content, elements, mixed content or none |
| [toml::kind](toml-kind.md) | `toml.h` | the kind of a TOML value: table, string, integer, float, boolean, the four dates and times, array |
| [uuid::variant_kind](uuid-variant_kind.md) | `uuid.h` | the variant field of a UUID: NCS, RFC 9562, Microsoft, reserved |
| [value_kind](value_kind.md) | `family.h` | the kind of a document's value in the names every tree format shares: null, boolean, number, string, bytes, array, map, other; every document's `value_kind()` |
| [xml::canonical_method](xml-canonical_method.md) | `xml.h` | the canonicalizations: Canonical XML 1.0, 1.1, Exclusive XML Canonicalization 1.0 |
| [xml::kind](xml-kind.md) | `xml.h` | the kind of a node of a tree: an element, a text, a comment, an instruction, or none |
| [xml::token::kind](xml-token-kind.md) | `xml.h` | the kind of a token of the XML reader: a start, an end, a text, a comment, an instruction, the DOCTYPE |
| [xpath::kind](xpath-kind.md) | `xpath.h` | the seven kinds of node of XPath's data model |
| [xpath::result_type](xpath-result_type.md) | `xpath.h` | the type of an expression's value: node-set, boolean, number, string |
| [yaml::kind](yaml-kind.md) | `yaml.h` | the kind of a YAML node: null, boolean, integer, float, string, sequence, mapping |

## Constants

| Constant | Header | Description |
|---|---|---|
| `sgcl_arc` | `asn1.h` | an [asn1::oid](asn1-oid/README.md) made by the compiler, `1.3.6.1.4.1.67295`: the arc of the SGCL Project's IANA Private Enterprise Number; its sub-arc `.1` is the examples' (of the docs and the tests), `.2` onward what the library defines for itself (none yet) |

## Mixins

The providers of the shared code of a family, which a class of the module derives for the members each gives it
([the mixins](mixin/README.md), `namespace sgcl::encoding::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [binary_text](mixin/binary_text/README.md) | `mixin/binary_text.h` | the whole of a radix codec over the radix the class holds — `base64`, `base32` |
| [document_ops](mixin/document_ops/README.md) | `mixin/document_ops.h` | the questions and conversions of a value, once for every tree format — the questions of its kind `is_bool` … `is_string`, the conversions `as_bool` … `as_double`, each an `optional` and with a fallback, `empty` — `json`, `toml`, `yaml`, `cbor`, `plist`, `json::token` |
| [file_format](mixin/file_format/README.md) | `mixin/file_format.h` | `load`, `save`, `async_load`, `async_save` over `parse` and `to_string`, once for every format kept in a file — `json`, `toml`, `yaml`, `xml`, `ini`, `dotenv`, `icalendar`, `vcard`, `email`, `plist` |

## Families

What a class of the module declares in its `families` line and what a function asks of it
([the families of encoding](family/README.md), `namespace sgcl::encoding::family`); a test checks a member with
`req::declares<T, encoding::family::x>`.

| Family | Header | Description |
|---|---|---|
| [binary_text](family/binary_text.md) | `family.h` | bytes as text and back: `base64`, `base32`, `hex`, `ascii85`, `quoted_printable` |
| [builder](family/builder.md) | `family.h` | a node made a part at a time: `json::builder`, `xml::builder` |
| [document](family/document.md) | `family.h` | a value of a tree format, its kind, its text and its members: `json`, `toml`, `yaml`, `cbor`, `plist`; implies `sgcl::family::text` |
| [file_format](family/file_format.md) | `family.h` | a value kept in a file of its format: `json`, `toml`, `yaml`, `xml`, `ini`, `dotenv`, `icalendar`, `vcard`, `email`, `plist` |
| [token_reader](family/token_reader.md) | `family.h` | a text read a token or a record at a time: `json::reader`, `xml::reader`, `csv::reader` |
| [token_writer](family/token_writer.md) | `family.h` | a text written a piece at a time over a writer: `json::writer`, `xml::writer`, `csv::writer` |

## See also

- [Benchmarks](benchmarks.md): the byte codecs, JSON, CSV and XML against Go's packages
- [expected](../core/expected/README.md): the value or the error
- [io](../io/README.md): the streams a codec reads and writes
- [hash](../hash/README.md): checksums of the same bytes
- [The modules](../README.md)
