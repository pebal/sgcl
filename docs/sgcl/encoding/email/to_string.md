[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::to_string

```cpp
string to_string() const;                          // (1)
string to_string(const write_options& o) const;    // (2)
```

The message as text: the head's fields in their order (MIME-Version: 1.0 before the content fields when it has
none), folded at 78 characters, the body with each part's transfer encoding, CRLF line breaks.

1. For a transport of 7 bits: every byte ASCII, the Bcc field written.
2. As `o` says ([write_options](../email-write_options.md)): 8bit content, UTF-8 in the head, the Bcc or not.

A boundary is drawn at random for each multipart that has none and checked against what is written inside it; a
parsed multipart keeps its own when the content does not hold it. The boundaries are checked in one pass over the
text, and a boundary found inside is drawn again and the message written again, eight times at most.

Every level of the parts is written, however deep the program nested them, by a stack of the writer's own and not
a call a level; [parse](parse.md) refuses nesting past [limits](../email-limits.md)`::max_depth` (32 by default), so
a message nested deeper reads back only under a limit raised to take it.

A line of a field is never longer than the 998 characters of RFC 5322 §2.1.1. In an unstructured field (Subject and
the like) a word longer than a line holds goes as RFC 2047 encoded words, each of at most 75 characters, which a
reader joins back: [subject](subject.md) of the message parsed is the same text. In the other fields — the
addresses, Message-ID, References, the Content-* fields and the rest written as they are — such a word cannot be
written, and is refused. A field read by [parse](parse.md) is written as it came.

## Parameters

| Parameter | Description |
|---|---|
| `o` | how the message is written |

## Return value

The text.

## Complexity

Linear in the size of the message.

## Exceptions

`invalid_argument` for a field other than an unstructured one with a word that does not fit a line of 998
characters.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;


int main() {
    encoding::email m("a@example.com", {"b@example.com"}, "Hi", "Treść");
    m.set_date(time::datetime::from_unix(1791203400, time::zone::utc()));
    m.set_message_id("1@example.com");

    m.add_bcc("hidden@example.com");
    encoding::email::write_options o;
    o.allow_8bit = true;
    o.write_bcc = false;
    println("{}", m.to_string(o));
}
```

Output:

```text
Date: Mon, 05 Oct 2026 12:30:00 +0000
Message-ID: <1@example.com>
From: a@example.com
To: b@example.com
Subject: Hi
MIME-Version: 1.0
Content-Type: text/plain; charset=utf-8
Content-Transfer-Encoding: 8bit

Treść
```

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::email m("a@example.com", {"b@example.com"}, "Hi", "body");
    m.set_subject(string(1200, 'a'));
    auto back = encoding::email::parse(m.to_string()).value();
    println("{}", back.subject() == m.subject());

    m.set_message_id(string::concat(string(1200, 'a'), "@example.com"));
    try {
        println("{}", m.to_string().size());
    } catch (const invalid_argument& e) {
        println(e.what());
    }
}
```

Output:

```text
true
sgcl::encoding::email: a header field with a word that does not fit a line of 998 characters
```

## See also

- [write_to](write_to.md), [save](save.md)
- [write_options](../email-write_options.md)
- [email](README.md)
