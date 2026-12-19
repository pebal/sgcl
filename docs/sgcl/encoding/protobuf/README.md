[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::protobuf

```cpp
#include <sgcl/encoding/protobuf.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class protobuf;
}
```

`sgcl::encoding::protobuf` is [Protocol Buffers](https://protobuf.dev/programming-guides/encoding/): the wire format of
proto2 and proto3 and proto3's JSON mapping, for the program's own types described by their fields
([field_list](../../core/field_list/README.md)) with the [numbers](../../core/field_list-field/number.md) of the fields: `f.add("name",
name).number(1)`. One description serves JSON, XML, CBOR and protobuf. `tools/sgcl_protoc.py` writes the types of
`.proto` files as such structs, protoc reading the files, and with `--grpc` a client and the handlers of each
service for [net::grpc](../../net/grpc/README.md); Go's standard library has no protobuf.

## Rules

- **A field's type gives its wire type**: `bool`, the integers and the enums are varints, an enum of an unsigned type
  as the unsigned number it is
  ([zigzag](../../core/field_list-field/zigzag.md): sint32, sint64; [fixed](../../core/field_list-field/fixed.md): fixed32, fixed64, sfixed32, sfixed64),
  `float` and `double` fixed32 and fixed64, a [string](../../core/string/README.md) and a `vector<byte>`
  length-delimited, a type with `describe` a message. An `optional` or a `tracked_ptr` is a field with presence; a
  container is repeated; a map is repeated entries of a key (1) and a value (2), keyed by a string, an integer or a
  `bool` (a varint 0 or 1), the key's and the value's encodings set by [key_zigzag](../../core/field_list-field/key_zigzag.md),
  [key_fixed](../../core/field_list-field/key_fixed.md), [value_zigzag](../../core/field_list-field/value_zigzag.md) and
  [value_fixed](../../core/field_list-field/value_fixed.md); an `optional<variant<...>>` with [oneof](../../core/field_list-field/oneof.md) is a oneof.
- **A repeated field and a map hold single values**: numbers, strings, bytes and messages. The format has no list of
  lists, no map in a list, no list or map as a map's value, in an `optional`, behind a pointer or as a oneof's
  alternative, and none of a pair, a tuple, a json value or a variant with no oneof anywhere. The four functions
  refuse such a field alike: [encode](encode.md) and [to_json](to_json.md) throw `invalid_argument` with the field's
  name, decided from the field's type, so for an empty list as for a full one, before a byte is written;
  [decode](decode.md) and from_json answer `type_mismatch` ("a repeated field inside another", "a map inside another
  field") where the input gives the field. A list inside a list is written as a list of messages that hold one each.
  A `vector<byte>` and an `array<byte, N>` are bytes, a single value, wherever they stand.
- **A fixed array is a repeated field of exactly its length**, an `array<T, N>` and a `std::array<T, N>` alike: written
  as a `vector` of N elements is, read when the message gives N elements, over all the field's occurrences, packed or
  not, and `type_mismatch` for another count ("an array of another length than the field's"), found before an element
  is stored. A field not given at all leaves the array what it holds.
- **Through a view's value form**: a value a view gives a value form (an entry's own view over that entry's values,
  in its `optional`s, containers and a map's values; the call's view over every value of its type) is written as the
  form's getter gives it and read through its setter, its wire type the form's value's: a repeated field of such
  values packed when that value is a packable number (unless [unpacked](../../core/field_list-field/unpacked.md)),
  one occurrence an element when it is a string, bytes or a message; the reader takes both spellings of a packable
  one. [to_json and from_json](to_json.md) write and read the same values. A form over a map's key type is not
  applied: a key is written and read as its own type.
- **Written as protoc writes**: the fields in the order of their numbers; a plain scalar only when it is not its
  default (proto3's implicit presence), always when it is [required](../../core/field_list-field/required.md) (proto2's required); a
  present `optional` always; a message held by value always; a repeated number packed unless
  [unpacked](../../core/field_list-field/unpacked.md); the unknown fields kept by [keep_unknown](../../core/field_list/keep_unknown.md) after
  the known ones.
- **Read as protobuf reads**: a scalar given twice is the last one; a message given twice is merged, read once of the
  bytes of all its occurrences (their repeated fields and maps together, the last entry of a key winning); a repeated
  field packed or not, in pieces anywhere in the message; an int32 field, and a 32-bit key of a map, takes the low 32
  bits of a wider varint (a sint32 one unzigzagged after), and an enum of a type narrower than 32 bits the low bits of
  its width, read as a signed number; an enum of an unsigned type takes the varint's value whole where the type holds
  it, else those low bits where it holds them, else `out_of_range` (an 8-bit one's 200 is 200, its 300 is 44, its 456
  and a negative int32's ten bytes refused), protobuf leaving an enum wider or unsigned than its int32 to the
  implementation; a string key of a map is checked to be UTF-8 as a string
  field is; a map's entry without its key is the key type's default (0, `false`, `""`), one without its value
  the value's (a message an empty one, also behind a `tracked_ptr`); a field whose number the type has none of
  skipped, or kept by keep_unknown and written back; a proto2 group skipped whole.
- **Input from outside is bounded**: messages nested at most [max_depth](../protobuf-options.md) (100) inside the
  outer one, and 100 in [from_json](to_json.md), a length never past the end, a varint never past ten bytes, a proto3
  string checked to be UTF-8. The writers write messages 128 deep inside one another at most. The thread's stack
  bounds none of these, save, reading, through a list, a `vector` or a `deque` of messages by value, or a map that
  holds entries before the data is read, or, writing, through a set, a map or a list, or a getter whose value cannot
  be copied ([How it works](#how-it-works)). A `vector`'s or a `deque`'s pointers to messages are read at any depth.
- **The JSON of proto3**: the fields by their lowerCamelCase names, 64-bit integers as strings, bytes in base64, enums
  by their [names](../../core/field_list-field/names.md), NaN and the infinities as strings, the defaults left out, a `bool` key of a map
  as `"true"` or `"false"`; read back from either name (a field given under both, or two alternatives of one oneof, is
  `duplicate_key`), numbers as numbers or strings (a `float` past its range `out_of_range`), either base64. The
  well-known types' own forms (Timestamp as RFC 3339, Duration, the wrappers, Any) are not given: they are written as
  the messages they are.

## How it works

[decode and merge](decode.md), [encode](encode.md), [to_json and from_json](to_json.md) go through messages nested
inside one another without a call a level. encode and decode take a field that may hold messages (a message field, a
repeated field's elements, a map's entries when writing and its values when reading) in its place, by calls, but at
most two messages deep inside the message the call or one of its frames is on, a constant of the library whatever
the data; a message nested deeper, and from the first element, entry or field that holds one the rest of its
container or message, goes on a frame of a stack of the call's own. So a message of numbers, strings, empty
containers and small messages costs no frame; a chain whose message field is its message's last (a linked list) is
read and written in its caller's place and costs none either; a chain whose message field comes before other fields
costs up to a frame a level. to_json and from_json take a frame for each message they go into. Writing, the elements
of a `vector`, a `deque` or a fixed array go on frames that find each element by its index when it is written, its
count read again, and a place inside it again after the program's code ran (below); reading, so do a fixed array's
and a `vector`'s or a `deque`'s pointers to messages. A set's, a
map's, a list's and another sequence's elements (an immutable one's) are written inside the container's own
iteration, by calls, and so is what lies below them; a list's, and a `vector`'s or a `deque`'s messages by value, are
read one at a time (below). The first eight frames lie inside the call, on the caller's stack, deeper ones in blocks
on the heap that double as the nesting grows, freed when the call returns. So the depth a call reads save through
lists and sequences of messages by value, and writes save through sets, maps and lists, is bounded by its limit,
never by the thread's stack: with
`max_depth` raised, decode reads a message nested 2 000 deep on a thread of 128 KB. The limits are those of
acceptance and stay where they were: decode and merge take `max_depth` messages inside the outer one (100 by default;
a proto2 group skipped counts against the same limit, counted from the message it is in) and answer the next with
`depth_limit`; from_json takes 100 the same way; encode and to_json throw `invalid_argument` for messages nested
deeper than 128, which is where a cycle of `tracked_ptr` ends. A level of a chain of messages, the message read or
the output written included, is held by the tests under 3 KB in decode (most of it the lists of fields decode keeps
for each depth of the call), 338 bytes in from_json, 63 bytes in encode and 645 bytes in to_json, the hold of the
level's object below included where one is taken (below).

decode and merge read a message's fields in the order of its type, whatever the order of the data: each message's
bytes are walked once first, each field's occurrences counted and the unknown ones kept, and where the fields come in
the type's order (as protoc and encode write them, a field's occurrences together or after the earlier fields') that
walk also puts each occurrence's place in the input in order, 4 bytes a place; where one comes after a later field (a
repeated field in pieces, a field given again after another), a second walk over the message's bytes puts every place
by its field, in the data's order inside a field. A field's number is found by a binary search over the type's
numbers, sorted at the type's first message in the call (12 bytes a number, the first 16 inside the depth's lists);
from the type's second message in the call, a number below 1024 is found in a table indexed by the number, made then
where the type's numbers are compact (a table of at most 4 n + 16 places over n numbers; 12 bytes a place up to the
type's largest below 1024, at most 12 KB), a larger or a sparse one still by the search. A type met at a second place
in the call sorts its numbers again, into an index of the call's own; a type described object by object sorts them for
each message, without the table. Nothing of this depends on the order the data took but the time of the second walk:
the message read is the same.

A value that may hold a message is kept while the messages under it are walked. Writing, the value a getter of a
[mapper_view](../../core/mapper_view/README.md) returns is copied into a managed object for that time; reading, the
value a setter of a [mapper](../../core/mapper/README.md) takes is made as a managed object, filled, then given to the
setter. An object a pointer leads to is held while its message is open, writing and reading, by a `vector` of
`tracked_ptr` the call keeps on the caller's stack (8 bytes a level in its managed block, which doubles): a getter, a
value form or a setter that lets go of the program's last pointer to it does not end it under the walk, which writes it
as it stood or reads into it, and leaves it to the collector after. Reading, decode and merge take that hold only
where the program's code may run in the call: a [mapper](../../core/mapper/README.md) given, or a type the message
reaches with a setter, a value form, a text type of the program's, a `describe` run on each object, a container of the
program's own, a set or a map under a hash, an equality or an order of the program's or keyed by a text type, a oneof,
a tuple, a json value or any other type the reader does not look into. A call whose types reach none of these holds
nothing a pointer leads to, as nothing the reader counts as the program's code runs in it while the walk fills the
object (what that leaves out: the limit on [decode's page](decode.md#return-value)): the call's type is looked at
when the call meets its first pointer, at most once a call, and past 16 of its message types or 64 entries waiting to
be looked at it counts as the program's code and the holds are taken; a call that meets no pointer does not look
(DESIGN 1609). No place inside a `vector`'s, a `deque`'s or a fixed
array's element is kept across the program's code. Writing, a place inside such an element by value (the element, a
message by value inside it at any depth, an optional's value or a oneof's alternative among them) is kept as an anchor,
the container and the index and the steps down from the element (64 bytes an anchor, in plain blocks of the call, the
first eight inside it), and found again before it is read when the program's code ran since it was found: a getter, a
value form, a text type's text, a `describe` run on each object, a map's key of a text type, a container of the
program's own (its count, its elements and its iteration), a getter's value destroyed after its callback. After a
growth the rest of the element is written from where it lies now, after an erase or an insert in front of it from what
the container holds at its index then; an index past the count, an optional emptied or another alternative set is a
value gone, and the call ends in `std::logic_error`, nothing read from where the value lay. Every optional's value and
oneof's alternative is so anchored to its holder, inside such an element or not, and a bytes field of a sequence type
of the program's own is read as the program's code: its count and its `data()`, each followed by the place found again,
before a byte is read from the block `data()` gave, so that it is never written whole where it is met (a field of it
costs the walk of a field that may hold a message, its elements in a `vector` written by index). Reading, the value made in an optional
or as a oneof's alternative is anchored the same way while it is read, and found again after a setter, a value form, a
text type's `from_text`, a `describe` run on each object, a container of the program's own or a key's `from_text`; gone,
the call ends in `std::logic_error`, nothing written into it. A container inside such a value, which core fills inside
one call of its own (each element read into a place of core's and then added, each map key made by its `from_text` and
the entry then put into the map or into a map of core's assigned at the end), is asked again inside that call: after
each element is read, before core adds it; after a container of the program's own added the element before, and after
the last, before core's assignment (a bytes field of a sequence type of the program's own among them: decode sets a
contiguous one at once, by its `resize` and one copy into its `data()`, the places tested after its `resize`, its
`data()` and its `size()` and before the copy; from_json fills it a byte at a time through its `clear` and `push_back`,
a call and a check a byte; a contiguous one of the library's or std's is copied at once); between one key and the
next, and before the map is assigned; and a value form's object after its value is read, before core gives the value to
the form's setter; and inside core's reading of a container of the program's own that core builds apart or gathers,
after each of its calls that no read follows (its default constructor, an add that gives a new container, its
constructor from two iterators, the assignment of what core built). Gone there (moved with a `vector`'s element too), the call ends in `std::logic_error`. A `resize`
of such a bytes field that leaves it shorter than the input's bytes ends decode in `type_mismatch` with nothing
copied, never a copy past its end. Not seen,
limits of core's until its value operations let the reading see them (DESIGN 1510, 1511): the program's code inside one
write of core's, that is a comparison or a hash of the program's while core puts an element into a set or a map, and a
text type's `from_text` whose value
core assigns straight after into the optional that `from_text` emptied (the reading then throws before the next field;
the assignment itself is core's); such code must not do it. An object a pointer leads to is held while its value is
read, also where that value is a number, a string or a text type's: a `from_text` that lets go of the pointer leaves the
object to be filled and then collected, never written into after it was freed. A field read with no
program's code between (a number, a string, a container of them) costs a comparison of a counter.
A map of the library's (`map`, `sorted_map`, `ordered_map`,
their multi forms, a class derived from one) whose values are leaves (numbers, booleans, enums, strings, the library's
bytes, text types) and whose entries run the program's code (a value or a key of a text type) is written entry by
entry, encode and to_json alike, with the node of every entry held from the start (a word and two places an entry, on
one block the call's writer keeps for every map it holds, its room grown by doubling, and 48 bytes a level of held
containers open inside one another, the walk's state, on the same block): an entry the program's code
erases before the walk reaches it is passed over, one it adds is not written, and each key is written from a copy made
while its entry is there. Such a map that the program's code moves by a copy (a vector it lies in grown, its items
copied) ends the call in `std::logic_error`, its last entry's code included, since which entries of the copy were
written cannot be told; one moved with its nodes (its move) is written on. A set, a list and a map of the library's whose elements or
values may hold messages are written the same way where their writing may run the program's code anywhere below (a
getter, a setter or a value form of a view, a type's own text, a describe made object by object; package 1576), the
element's frames run inside the walk, by calls, and an element erased while it is written, its last getter included,
ends the call in `std::logic_error`; where no code of the program runs below them they keep the container's own
iteration, which nothing then changes, and its stack a level. Any other container's element is written inside its own
iteration: a map of std's or the program's own, a `flat_map`, a map whose key has its own JSON form. There one a
getter erases before the iteration meets it is not written, and one that the program's code erases while it is
written is a limit (below). Reading a repeated field whose elements may hold messages,
a `list`'s elements, and a `vector`'s or a `deque`'s messages by value, are read one at a time, each whole before it is
added: a setter given element k sees the container holding the elements before it, what it erases of those stays erased,
what it adds stays before the elements read after, and the read goes on and adds every later element; a setter that
grows or shrinks the container moves no element being read. A `vector`'s or a `deque`'s pointers to messages get their
slots made first, each found by its index when it is read, the count read again, its object made there and filled by
frames: a setter that shortens the container ends the field there, and a setter must not rely on what the container
holds while it is read. A set or an immutable sequence that holds no elements takes elements that can hold no message
inside them (a message whose every field is a number, a string, bytes or a container of them, with no setter, view or
oneof) one at a time as it adds them, nothing made apart; other elements, and every element of one that holds some, are
made apart in a managed block, read where they lie and moved in at the field's end. A map's values are read inside the
map's own call, two levels deep at most; deeper ones are made apart the same way. A merge into a repeated field that
already holds elements writes those to the wire format, a `vector`'s, a `deque`'s or a fixed array's by index as encode
writes them (a set's or a list's of std's whose elements a view's value form stands over from copies made first), and
reads them again in front of the new ones. The field is touched only once it is known that no old element will be
refused when read back. Numbers, booleans, enums of every underlying type and bytes read back as they were written; a
message too, but for what the elements' types and the call decide:

- Where only a string's UTF-8 or the unknown fields a message keeps ([keep_unknown](../../core/field_list/keep_unknown.md),
  which the program may set) may refuse one (no view in force over the elements' types, no text type, no required
  field or setter, a map's keys strings, integers or booleans, each type one the reader reads), nothing is made apart:
  what may refuse is checked as the old elements are written. A field of strings has the old elements' bytes checked
  once, as a whole (string by string where they are not UTF-8 as a whole), the strings then set without the check
  again. Messages holding strings have every string checked as it is written, a map's string keys included. The
  unknown fields a message keeps are read as the reader reads them: one cut short, one with the number of a field the
  message has, a group, a wire type of 6 or 7 or a field number of 0 makes the field's old elements read back apart.
- Where more may refuse one, every old element is read back apart first: the program's code (a value form's setter, a
  type's `from_text`, a required field), a container or bytes of the program's own, a set or a map under the program's
  order or hash, a type described object by object, a fixed array that is not bytes (whose elements an empty
  `optional` or pointer leaves one short), and a shape protobuf has no form for (a container or a map inside an
  optional, a pointer, a container or a map's value), which encode refuses and a merge leaves to the reading back; so
  are
  an element whose messages lie deeper inside one another than `max_depth` lets the data's place hold, a message
  whose description gives a field number past 2^29 − 1 or one number to two fields, and an element's type larger than
  this check follows (nested past eight levels, holding more than 64 types, a message of more than 32 fields or more
  than about 16 waiting to be looked at). An integer, an enum, a boolean or a floating number
  is read into one scratch element, an integer's, an enum's or a boolean's value kept in plain memory of the call and
  taken from there, its setter run once; a floating number's is read again in its place (a signalling NaN would not
  come through a double unchanged). Another type is read into a managed block of the old elements' count and read
  again in its place, its setter or `from_text` run a second time.

Two refusals are made before the field is touched without reading the old elements apart: an old element of 4 GiB or
more, `limit_exceeded`, and old elements holding lists, `vector`s or `deque`s of messages by value, which are read by
calls (below), where the stack left would not hold their reading, `depth_limit`, "messages nested too deep for the
stack left". The first is the reader's own bound (its places are 32-bit, as decode's input); the second asks, for each
level of such containers in the elements' types, a quarter of the reserve the stack's check keeps (32 KB in an
optimized build) beyond that reserve, where a level takes at most about 2.5 KB (below: 101 levels read on 256 KB).

A field of numbers, booleans, enums or bytes with no view over them, and messages of those, pay none of this. What a
call keeps grows only with the data and the message: its frames and anchors with the depth, which the limits bound, a
block made apart with the elements the data gives or a merged field holds.

Four cases still take the thread's stack a level, under a check of the stack left that answers with an error before
it runs short, never with a crash:

- **encode and to_json through a set, a map or a list** whose elements hold messages (and another sequence that is not a
  `vector`, a `deque` or a fixed array): the element and what lies under it are written inside the walk of the
  container, by calls: over the held nodes of a set's, a list's or a map's of the library whose elements' writing may
  run the program's code (package 1576), else inside the container's own iteration, which alone keeps an element
  another actor may erase meanwhile (a concurrent container's), written as the iteration meets it or not at all. A hashed map
  (`map`), whose order is no order, is written in the order of its keys' texts all the same: each entry is written as
  the iteration meets it, its key's text and where its bytes begin kept aside (a record of 32 bytes and the key's text
  an entry, in plain blocks that double), and the entries are put in that order once the iteration has ended, which
  copies the map's bytes twice more, through the end of the output. For entries of about 13 bytes with keys of 5, that
  is about 67 bytes of peak an entry more than a sorted map takes, freed when the call returns. to_json sorts the
  members' positions (8 bytes an entry) and puts a map's whole values in that order where they lie, and copies the
  members of a map whose values are messages once more. The entries the program's code erased before the iteration met
  them are not written. A list and a set of std's (`std::list`, `std::forward_list`, `std::set`, `std::multiset`, the
  unordered ones) whose elements' writing runs the program's code (a view of the call over their type, or over a type
  inside an optional, a pair, a tuple, an array or a vector of them, looked for through the first element: its getters)
  are written from copies of the elements made first, by core's walk, which runs none of the program's code,
  each copy as an element of its own (numbers that take the packed form are packed, through the value form in force,
  as in any other container), texts, numbers, booleans and enums through one scratch element filled again for each
  element (a getter must not keep the address of its argument past its return): that code sees what the container held
  when the writing began and may erase from it meanwhile; a map of std's whose values' writing runs such code is
  copied first the same way, its keys' texts and its values, and written from the copies in its own order (package
  1576; its costs as [json::stringify](../json/stringify.md) says). An element that the program's code erases from a
  container written by its own iteration (a map of the program's own, a `flat_map`, a map whose key has its own JSON
  form) while that element is written is the limit of this form: the iteration hands it out with no owner of its own,
  so the rest of it is read where it lay, a destroyed element, and the iteration goes on from it. The program's code
  may erase such a container's other elements, never the one being written. The bytes of a sequence type of the program's own that core
  reads through its iteration, one without `resize` (core gives `data()` only to a contiguous type with `resize`), are
  the same limit: their count is asked and the place found again before the iteration, and a `begin()` or an iterator
  that empties or changes what holds them is read on inside core's iteration, destroyed; such code must not do it. Past
  the check, `invalid_argument`, "messages nested too deep for the thread's stack (in a set, a map or a list, written by
  calls)". A thread of 128 KB writes all 128 messages through maps, sets or lists held as members in an optimized build
  where no code of the program runs below them (their own iteration), and a thread of 48 KB is refused them; through
  lists whose messages a getter reads at every level (the held walk) encode and to_json write all 128 on 128 KB too,
  to_json's stack a level no more than the iteration's, encode's a little more (on arm64, optimized: encode 496 bytes
  a level under Homebrew clang 23 and 544 under Apple clang 21, about 470 and 480 through the iteration, to_json 624
  and 672; the frames are the compiler's, and one
  that lays them out larger may stop before 128 levels, by the check); through a getter that returns the container,
  which the call copies and holds, to_json takes more stack a level and may stop before 128 KB, and so may a build
  with assertions.
- **decode and from_json through a list, a `vector` or a `deque` of messages by value** (and another sequence filled in
  place): each element is read in the container's own call that adds it, and so is what lies below it. Past the check,
  `depth_limit`, "messages nested too deep for the stack left". In an optimized build 101 messages inside one another
  (the readers' limit) are read through lists of pointers on a thread of 192 KB and through lists and vectors of
  messages by value on one of 256 KB (decode on 192 KB; a deque's go the way a vector's go), and a thread of 128 KB
  is refused them; a build with assertions, whose calls
  take more stack, may stop before. The elements are read so because only the element being read is kept, outside the
  container until it is whole: a setter that erases or adds elements of the container moves none being read, and no
  place of one is kept across the program's code. A `vector`'s or a `deque`'s pointers to messages are read by frames
  at any depth.

- **encode and to_json through a getter whose value cannot be copied** (a getter, or a value form, returning a type
  without a copy constructor) on the way to a message: the value lives only inside the getter's call, so what lies
  under it is written there. Past the check, `invalid_argument`, "messages nested too deep for the thread's stack
  through getters whose values cannot be copied". A thread of 128 KB writes all 128 messages through such getters in
  an optimized build; a build with assertions, whose calls take more stack, may stop to_json before. A getter whose
  value can be copied, and a member, take no stack a level.
- **decode and merge into a map that already holds entries,** its values messages: the values given are merged into
  the map inside the map's own call. Past the check, `depth_limit`, "messages nested too deep for the stack left".
  Data from outside meets it only through the maps that hold entries before the data is read: those of the message
  merged into, once for each such map, and those a default constructor fills, at every level of the data, in a
  decode as much as in a merge. For a type whose default constructor fills such a map, a thread of 128 KB reads
  about 90 levels of it (two messages each) in an optimized build, so the default `max_depth` ends the data first,
  and about 23 in a build with assertions. The maps of the messages the data itself makes are new and empty and
  take no stack.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `options` | what a decoding accepts: [protobuf::options](../protobuf-options.md) |

## Member functions

| Function | Description |
|---|---|
| [encode](encode.md) | a message in the wire format (static) |
| [decode, merge](decode.md) | a message from the wire format, or read into one there is (static) |
| [to_json, from_json](to_json.md) | proto3's JSON mapping (static) |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct person {
    string name;
    int32_t id = 0;
    vector<string> emails;
    vector<byte> unknown_fields;

    void describe(field_list& f) {
        f.add("name", name).number(1);
        f.add("id", id).number(2);
        f.add("emails", emails).number(3);
        f.keep_unknown(unknown_fields);
    }
};

int main() {
    person p{"Ala", 7, {"ala@example.com"}, {}};
    vector<byte> wire = encoding::protobuf::encode(p);
    println(encoding::hex::encode(wire));
    auto back = encoding::protobuf::decode<person>(wire).value();
    println("{} {} {}", back.name, back.id, back.emails[0]);
    println(encoding::protobuf::to_json(back).to_string());
}
```

Output:

```text
0a03416c6110071a0f616c61406578616d706c652e636f6d
Ala 7 ala@example.com
{"name":"Ala","id":7,"emails":["ala@example.com"]}
```

## See also

- [field](../../core/field_list-field/README.md): [number](../../core/field_list-field/number.md), [zigzag](../../core/field_list-field/zigzag.md), [fixed](../../core/field_list-field/fixed.md), [unpacked](../../core/field_list-field/unpacked.md), [oneof](../../core/field_list-field/oneof.md)
- [field_list](../../core/field_list/README.md): [keep_unknown](../../core/field_list/keep_unknown.md)
- [cbor](../cbor/README.md): the other binary format
- [sgcl::encoding](../README.md)
