[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::to_xml, to_binary

```cpp
string to_xml() const;                      // (1)
vector<byte> to_binary() const noexcept;    // (2)
```

1. The XML form: the declaration, the DOCTYPE, `<plist version="1.0">`, and the value with a tab a level, as Xcode and
   plistlib write it. A string or a key that holds a control character other than tab, line feed and carriage return
   has no XML form (XML 1.0 cannot hold U+0001, not even as a character reference) and is refused, as plistlib
   refuses it; so is one that is no UTF-8, which no reader of XML takes.
2. The binary form, `bplist00`, which holds any UTF-8 string, control characters too: each container an object of
   its own, a container held in several places (a value shared, a property list read with shared containers) one
   object referred to from each, as plistlib writes it; each equal string, number, date or data one object, the
   offsets and references as small as the count needs. When the values reachable from the top, a shared container
   counted at every place, are more than [parse](parse.md) takes from the bytes (4 a byte and 4096 more), each place
   gets a copy of its container, so that the bytes read back, while the value holds at most 1,048,576 values; a
   larger one is written shared, as plistlib writes it, and parse refuses it. A string that is no UTF-8 is written as
   if it were and does not read back as it was: a property list holds UTF-8 text.

## Parameters

None.

## Return value

The text, or the bytes.

## Complexity

Linear in the size of the value; (2) with copies, linear in its values counted at every place.

## Exceptions

- (1) `invalid_argument` for a string or a key holding a control character other than tab, line feed and carriage
  return, or one that is no UTF-8.
- (2) None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::array({true, 1.5});
    print(p.to_xml());
    println(p.to_binary().size());
}
```

Output:

```text
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<array>
	<true/>
	<real>1.5</real>
</array>
</plist>
56
```

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::array({"ring\x07"});
    try {
        print(p.to_xml());
    } catch (const invalid_argument& e) {
        println(e.what());
    }
    auto back = encoding::plist::parse(p.to_binary()).value();
    println("{}", back == p);
}
```

Output:

```text
sgcl::encoding::plist::to_xml: a string with a control character or no UTF-8, which XML cannot hold
true
```

## See also

- [parse](parse.md)
- [load, save](load.md)
- [sgcl::encoding::plist](README.md)
