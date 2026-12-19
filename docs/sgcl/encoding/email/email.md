[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::email

```cpp
email();                                                                    // (1)
email(string_view from, const vector<string>& to, const string& subject,    // (2)
      string_view text);
explicit email(const fields& f);                                            // (3)
email(const email& other) noexcept;                                         // (4)
```

1. An empty message: a Date of now, a Message-ID, a body of empty text.
2. A message of a text: From of `from` (one address, `"Alice <alice@example.com>"`), To of the addresses of `to`
   (each element as [add_to](add_to.md) takes it, one address or a list), the subject and the text (line breaks
   of any kind, written as CRLF), with (1)'s Date and Message-ID, the Message-ID at the domain of `from`.
3. A message of the [fields](../email-fields.md), named at the call by designated initializers or set on a
   variable one after another: [set_from](set_from.md), [add_to](add_to.md), [add_cc](add_cc.md),
   [add_bcc](add_bcc.md) for each element of their lists, [set_subject](set_subject.md), [set_text](set_text.md)
   and [set_html](set_html.md) called in this order for every field and element that is not empty, on (1)'s
   message. `fields{}` gives (1)'s message.
4. The handle of `other`'s message: the same message.

## Parameters

| Parameter | Description |
|---|---|
| `from` | the sender, an address as RFC 5322 writes one |
| `to` | the recipients, each element one address or an address list |
| `subject` | the subject, any text |
| `text` | the text of the body |
| `f` | the parts of the message, each one left empty not set |
| `other` | the message whose handle is copied |

## Complexity

(1–3) Linear in the size of the texts; (4) constant.

## Exceptions

- (2) `invalid_argument` when `from` is not one address or an element of `to` not an address list, as from
  [set_from](set_from.md) and [add_to](add_to.md).
- (3) `invalid_argument` when `f.from` is not one address or an element of `f.to`, `f.cc` or `f.bcc` not an
  address list, as from the setters; no message is made.
- (1, 4) None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    encoding::email m("Alice <alice@example.com>", {"bob@example.org", "Carol <carol@example.net>"}, "Hi",
                      "Hello.");
    println("{} | {}", m.from()->to_string(), m.to().size());
    println("{}", m.message_id().as_string_view().ends_with("@example.com>"));
    encoding::email same = m;
    println("{}", same == m);
    try {
        encoding::email bad("no address", {"bob@example.org"}, "Hi", "Hello.");
    } catch (const invalid_argument&) {
        println("invalid_argument");
    }
}
```

Output:

```text
Alice <alice@example.com> | 2
true
true
invalid_argument
```

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    encoding::email m({
        .from    = "alice@example.com",
        .to      = {"bob@example.org", "Carol <carol@example.net>"},
        .bcc     = {"archive@example.com"},
        .subject = "Hello",
        .text    = "Straight to your server.",
        .html    = "<p>Straight to your server.</p>"
    });
    println("{} | {} | {}", m.from()->addr(), m.to().size(), m.bcc().front().addr());
    println("{} | {}", m.subject(), m.body().content_type());
    try {
        encoding::email bad({.from = "no address", .to = {"bob@example.org"}});
    } catch (const invalid_argument&) {
        println("invalid_argument");
    }
}
```

Output:

```text
alice@example.com | 2 | archive@example.com
Hello | multipart/alternative
invalid_argument
```

## See also

- [fields](../email-fields.md): the parts of a message by name
- [set_from](set_from.md), [add_to](add_to.md), [set_text](set_text.md)
- [parse](parse.md): a message read
- [email](README.md)
