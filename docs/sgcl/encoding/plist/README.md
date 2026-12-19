[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::plist

```cpp
#include <sgcl/encoding/plist.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class plist
    : public mixin::document_ops<plist>
    , public mixin::file_format<plist> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::plist` is a property list, what Apple's systems keep settings in: an `Info.plist`, the defaults of an
application, a launchd job. One value, immutable, one word shared by copying, as [json](../json/README.md) is: a
dictionary, an array, a string, an integer, a real, a boolean, a date, data, or a UID. It is read from and written to
both forms, the XML one of `PropertyList-1.0.dtd` and the binary one (`bplist00`); Python's `plistlib` does the same,
Go's standard library has none. A value is a [document](../family/document.md), with the questions and the
conversions of every tree format: `p["port"].as_int(80)`, a string read as a number of the XML form (`"0x1F"` gives
31), and
[as_string](as_string.md) the text of any value, as the XML form writes it.

## Rules

- **Either form is read by its first bytes**: `bplist00` is the binary form, anything else the XML one, read by a
  scanner of its own (a property list is a few elements without attributes): the declaration, the DOCTYPE, comments
  and instructions passed over, CDATA sections, the five entities and character references read, line ends normalized
  as XML does.
- **XML**: a `<dict>`'s keys and values in turn, a key given twice an error; integers in decimal or `0x` hexadecimal;
  dates as `YYYY-MM-DDTHH:MM:SSZ` (and the shorter forms plistlib reads); data in base64, white space ignored. Written
  with a tab a level, as Xcode and plistlib write it.
- **Binary**: the trailer, the offset table and every object are checked to lie in the bytes, a reference to name an
  object, a container not to hold itself, the nesting to stay within 512. An object named by several references, a
  container too, is read once and shared; the values reachable from the top, a shared container counted at every
  place, are at most 4 a byte of the input and 4096 more. Written with each equal string, number, date or data once
  and each container held in several places once, referred to wherever it stands, as plistlib and CoreFoundation
  write it, unless parse would refuse that: then with copies ([to_binary](to_xml.md)), while the value holds at most
  1,048,576 values; a larger one is written shared and parse refuses it.
- **A string with a control character** other than tab, line feed and carriage return, or one that is no UTF-8, has
  no XML form: `to_xml` throws for it and `save` in the XML form refuses it; the binary form holds any UTF-8 string.
- **Dates** are instants in UTC: whole seconds in the XML form, microseconds in the binary one.
- **A UID** (NSKeyedArchiver's reference) has no XML form: written there as CoreFoundation writes it, a dictionary of
  `CF$UID`.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `kind` | the kind of a value: [plist::kind](../plist-kind.md) |
| `format` | the XML form or the binary one: [plist::format](../plist-format.md) |
| `member` | a key and its value: [plist::member](../plist-member.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](plist.md) | an empty dictionary, a boolean, a number, a string, a date |
| [data, uid](data.md) | data, a UID (static) |
| [array, dictionary](array.md) | an array, a dictionary (static) |
| [parse](parse.md) | a property list of either form (static) |
| [load, save](load.md) | a file's property list, a property list into a file |
| [to_xml, to_binary](to_xml.md) | the XML form, the binary form |

#### Observers

| Function | Description |
|---|---|
| [type](type.md) | the kind of the value |
| [value_kind](value_kind.md) | the kind in the names every tree format shares |
| [as_string, as_date, as_data, as_uid](as_string.md) | the text of the value; a date, data or a UID |

#### Element access

| Function | Description |
|---|---|
| [operator[], contains](operator_at.md) | a value by its key or its index; whether a key is there |
| [size, elements, members](size.md) | the elements of an array, the members of a dictionary |

#### New versions

| Function | Description |
|---|---|
| [set, erase, push_back](set.md) | with a key set, without one, with an element added |

#### From encoding::mixin::document_ops

The questions of the kind and the conversions, the same in every value of a tree format of the module
([mixin::document_ops](../mixin/document_ops/README.md)); a function over
[family::document](../family/document.md) takes the class.

| Function | Description |
|---|---|
| [is_bool](../mixin/document_ops/is_bool.md) | checks whether the value is a boolean |
| [is_int](../mixin/document_ops/is_int.md) | checks whether the value is a number, a whole number an `int64_t` holds |
| [is_uint](../mixin/document_ops/is_uint.md) | checks whether the value is a number, a whole number an `uint64_t` holds |
| [is_double](../mixin/document_ops/is_double.md) | checks whether the value is a number within a double's range |
| [is_string](../mixin/document_ops/is_string.md) | checks whether the value is a string |
| [as_bool](../mixin/document_ops/as_bool.md) | the value as a boolean where a conversion exists, or a fallback |
| [as_int](../mixin/document_ops/as_int.md) | the value as an `int64_t` where a conversion exists, or a fallback |
| [as_uint](../mixin/document_ops/as_uint.md) | the value as an `uint64_t` where a conversion exists, or a fallback |
| [as_double](../mixin/document_ops/as_double.md) | the value as a `double` where a conversion exists, or a fallback |
| [empty](../mixin/document_ops/empty.md) | checks whether the value has no elements and no members |

#### From encoding::mixin::file_format

The file's forms, the same in every format of the module kept in a file
([mixin::file_format](../mixin/file_format/README.md)); a function over
[family::file_format](../family/file_format.md) takes the class.

| Function | Description |
|---|---|
| [async_load](../mixin/file_format/load.md) | `load(path)` in a task (static) |
| [async_save](../mixin/file_format/save.md) | `save(path)` in a task |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | the same kind and value, and a string with the characters of a string |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto info = encoding::plist::dictionary({{"CFBundleIdentifier", "com.example.app"},
                                             {"LSMinimumSystemVersion", "13.0"},
                                             {"CFBundleVersion", 42}});
    auto back = encoding::plist::parse(info.to_binary()).value();
    println("{} {}", back["CFBundleIdentifier"].as_string(), back["CFBundleVersion"].as_int());
    print(back.to_xml());
}
```

Output:

```text
com.example.app 42
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleIdentifier</key>
	<string>com.example.app</string>
	<key>LSMinimumSystemVersion</key>
	<string>13.0</string>
	<key>CFBundleVersion</key>
	<integer>42</integer>
</dict>
</plist>
```

## See also

- [xml](../xml/README.md): the XML form's reader
- [json](../json/README.md), [yaml](../yaml/README.md), [toml](../toml/README.md): the other configuration formats
- [family::file_format](../family/file_format.md): the family it declares
- [sgcl::encoding](../README.md)
