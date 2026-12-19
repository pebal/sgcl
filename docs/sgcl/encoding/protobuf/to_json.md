[sgcl](../../README.md) › [encoding](../README.md) › [protobuf](README.md)

# sgcl::encoding::protobuf::to_json, from_json

```cpp
template<class T>
static json to_json(const T& message);                                         // (1)
template<class T>
static expected<T, error> from_json(const json& value);                        // (2)
template<class T>
static json to_json(const T& message, const mapper_view<T>& view);             // (3)
template<class T>
static expected<T, error> from_json(const json& value, const mapper<T>& m);    // (4)
```

proto3's JSON mapping.

1. The message as a JSON object: each field present by its lowerCamelCase name (`user_id` is `userId`), in the order of
   the numbers; 64-bit integers as strings, other numbers as numbers, NaN and the infinities as `"NaN"`, `"Infinity"`,
   `"-Infinity"`; bytes in base64 with padding; an enum by its [name](../../core/field_list-field/names.md), or its number when it has
   none (an unsigned type's as the unsigned number it is); a repeated field an array, a map an object, a message an object, a oneof by its alternative's name (left
   out when its variant is valueless by an exception, as [encode](encode.md) leaves it out); a default value of a field
   without presence left out. Messages go 128 deep inside one another at most, as
   [encode](encode.md)'s. A set's, a map's and a list's elements are written by calls, and so is what lies below them,
   with `invalid_argument`, "messages nested too deep for the thread's stack (in a set, a map or a list, written by
   calls)", where the stack runs low under them; a hashed map's members come in the order of their keys, put in it
   after the map's walk. A set, a list and a map of the library's node containers whose elements or entries run the
   program's code are walked by the held nodes of their elements, never by their own iteration (DESIGN 1558; package
   1576): an element erased before the walk reaches it is passed over, one added is not written, and an element
   erased while it is written, its last getter's code included, or the container moved by a copy (a vector it lies in
   grown by copying its items) while it is written, its last element's code included, ends the call in
   `std::logic_error`. A map of std's whose values run the program's code is copied first, its
   keys' texts and its values, and written from the copies in its own order: an entry that code erases meanwhile is
   written as it stood, one it adds is not. An element of a `vector`, a `deque` or
   a fixed array that the program's
   code changes while the element is written goes on from where it lies after a growth, from what the container holds
   at its index after an erase or an insert in front of it; an index past the count, an `optional` emptied or a
   oneof switched to another alternative while its value is written is a value gone, and the call ends in
   `std::logic_error`. A bytes field of a sequence type of the program's own is read as the program's code: its count
   and its `data()`, the place found again after each. An element the program's code erases from a container written
   by its own iteration (a concurrent one, a range over an iterator, the program's own, a `flat_map`, a map whose keys
   have a JSON form of their own), while it is written is a limit: it is read after, destroyed; so are the bytes of a
   sequence type of the program's
   own that core reads through its iteration (one without `resize`), whose `begin()` or iterator empties what holds
   them ([How it works](README.md#how-it-works)). So is a container of the program's own (a sequence, a set or a map)
   whose `begin()` or `end()`
   moves or destroys what the writing stands in (grows the vector it lies in): the writing goes on inside the
   destroyed container, and the behaviour is undefined (DESIGN 1624).
2. And back: a field by its lowerCamelCase name or its own, but not by both; a number as a number or as a string of
   one, a `float` field's within the range of a `float`; an enum by its name or its number (an unsigned type's up to its maximum); bytes in standard or URL
   base64, padded or not; `null` for the default. Messages go 100 deep inside the outer one at most. A list's
   elements, and a `vector`'s or a `deque`'s messages by value, are read one at a time as the container adds them,
   and what lies below each inside its own call, `depth_limit`, "messages nested too deep for the stack left", where
   the stack runs low under them: a setter given element k sees the elements before it, and the read adds every
   later one. A `vector`'s or a `deque`'s pointers to messages are each found by its index when it is read, so a
   setter that shortens the container ends the array there. A setter, a value form or a text type's `from_text` that
   empties the `optional` or switches the oneof whose value is being read, at any level above it, ends the call in
   `std::logic_error`, nothing written into what it destroyed.

3. (1) through a [view](../../core/mapper_view/README.md) of `T`: the view's readable entries of a number. A value of
   a kind that is no message is written as its kind writes it whatever the named entries of its view, and a value a
   view gives a value form as its getter gives it, field by field what [encode](encode.md) writes.
4. (2) through a [mapper](../../core/mapper/README.md) of `T`: its writable entries of a number, through their setters;
   a value whose mapper has a value form with a setter read as the setter's value type (a member, an element, a map's
   value) and given to it.

- (1–4) The depth takes memory on the heap, not the thread's stack, save through a getter whose value cannot be
  copied and, writing, through a set, a map or a list ([How it works](README.md#how-it-works)).

## Parameters

| Parameter | Description |
|---|---|
| `message` | a value of a type with `describe` |
| `value` | a JSON object |
| `view` | (3) the view the messages of `T` are written through |
| `m` | (4) the mapper the messages of `T` are read through |

## Return value

1. The object.
2. The message, or the [error](../error/README.md) with the path of the value: `unknown_field` for a name no field
   has, `duplicate_key` for a field given twice, by its lowerCamelCase name and its own, or for a second alternative
   of one oneof, `type_mismatch` for a value of another type, for an array or an object where the field's type has a
   list or a map inside another field ("a repeated field inside another", "a map inside another field") and for an
   array of another length than a fixed array's, `unsupported_value` for a pair, a tuple, a json value or a variant
   with no oneof, `out_of_range` (a number past a `float` field's range,
   `1e300`, among them), `invalid_character` for bytes that are no base64, `depth_limit` for messages nested deeper
   than 100 inside the outer one, or in a list, a `vector` or a `deque` of messages by value for a thread's stack run
   short.

## Complexity

Linear in the size of the message; n log n in the entries of a hashed map, sorted by their keys.

## Exceptions

- (1), (3) `invalid_argument` when messages nest deeper than 128 (a cycle of `tracked_ptr`, a chain too deep).
- (1), (3) `invalid_argument`, "protobuf::to_json: the field "rows" of T: …", for a message with a field of a type
  protobuf has no form for, as [encode](encode.md#exceptions) decides it; (3) also for a message its view gives as
  such a value.
- (3) `invalid_argument` when the thread's stack runs short under getters whose values cannot be copied, nested
  inside one another on the way to messages ([How it works](README.md#how-it-works)).
- (1), (3) `invalid_argument` when the thread's stack runs short under sets, maps or lists of messages nested inside
  one another ([How it works](README.md#how-it-works)).
- (1), (3) `logic_error`, "protobuf::to_json: … gone", when the program's code empties or changes what holds a value
  being written, as [encode](encode.md) says.
- (2), (4) `logic_error`, "protobuf::from_json: … gone", when the program's code (a setter, a value form, a type's
  `from_text`, a `describe` run on each object, a container of the program's own, a key's `from_text`) empties the
  `optional` or switches the oneof that holds a value being read: nothing is returned, nor written into what it
  destroyed, a container core fills included, but for the limits of core's [How it works](README.md#how-it-works) names.
- What the description throws.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class level { low, high };

struct event {
    string user_id;
    int64_t at = 0;
    level severity = level::low;
    vector<byte> payload;

    void describe(field_list& f) {
        f.add("user_id", user_id).number(1);
        f.add("at", at).number(2);
        f.add("severity", severity).number(3).names({"LOW", "HIGH"});
        f.add("payload", payload).number(4);
    }
};

int main() {
    event e{"u1", 1700000000000, level::high, {byte('h'), byte('i')}};
    encoding::json j = encoding::protobuf::to_json(e);
    println(j.to_string());
    auto back = encoding::protobuf::from_json<event>(encoding::json::parse(R"({"userId": "u2", "at": 5, "severity": 0})").value());
    println("{} {} {}", back->user_id, back->at, int(back->severity));
}
```

Output:

```text
{"userId":"u1","at":"1700000000000","severity":"HIGH","payload":"aGk="}
u2 5 0
```

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct reading {
    string sensor_id;
    float value = 0;

    void describe(field_list& f) {
        f.add("sensor_id", sensor_id).number(1);
        f.add("value", value).number(2);
    }
};

int main() {
    auto twice = encoding::json::parse(R"({"sensorId": "a", "sensor_id": "b"})").value();
    println(encoding::protobuf::from_json<reading>(twice).error().message());
    auto big = encoding::json::parse(R"({"value": 1e300})").value();
    println(encoding::protobuf::from_json<reading>(big).error().message());
}
```

Output:

```text
/sensor_id: a field given twice, by its JSON name and its own
/value: a number past a float's range
```

## See also

- [encode](encode.md)
- [json](../json/README.md)
- [sgcl::encoding::protobuf](README.md)
