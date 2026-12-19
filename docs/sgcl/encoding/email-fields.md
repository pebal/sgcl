[sgcl](../README.md) › [encoding](README.md) › [email](email/README.md) › fields

# sgcl::encoding::email::fields

```cpp
#include <sgcl/encoding/email.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class email {
    public:
        struct fields {
            string         from;
            vector<string> to;
            vector<string> cc;
            vector<string> bcc;
            string         subject;
            string         text;
            string         html;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::email::fields` is the common parts of a message by name, for the [constructor](email/email.md)
that takes them: set with designated initializers at the call, or one field after another on a variable before the
message is made. The names say which text is which, and name the copies and the HTML the positional constructor
does not take. A plain struct, its fields in the order of a message's head and then its body; the recipients are lists, so braces
without names, which would put a subject where a list of recipients stands, do not compile.

An empty field, or an empty element of a list, is not set: a message made without `from` has no From. RFC 5322
requires From in a message that is sent: [to_string](email/to_string.md) writes a message without one as it is,
and [net::smtp](../net/smtp/README.md)'s [send](../net/smtp/send.md) and [deliver](../net/smtp/deliver.md) refuse
one that has neither From nor Sender, unless their options say `null_sender` (a bounce, sent from `<>`). The parts a
message has beyond these — attachments, inline parts, other fields of the head — are set on the message by its
calls.

## Member objects

| Member | Description |
|---|---|
| `from` | the sender, one address (`"Alice <alice@example.com>"`), as [set_from](email/set_from.md) takes it; empty by default: no From |
| `to` | the recipients, each element one address or a list (`"a@x, B <b@y>"`) as [add_to](email/add_to.md) takes it; empty by default: no To |
| `cc` | the copies, each element as [add_cc](email/add_cc.md) takes it; empty by default: no Cc |
| `bcc` | the blind copies, each element as [add_bcc](email/add_bcc.md) takes it; written unless [write_options](email-write_options.md) say otherwise, never sent by [net::smtp](../net/smtp/README.md); empty by default: no Bcc |
| `subject` | the subject, any text, as [set_subject](email/set_subject.md) takes it; empty by default: no Subject |
| `text` | the text of the body, as [set_text](email/set_text.md) takes it; empty by default: the body's empty text |
| `html` | the HTML of the body, as [set_html](email/set_html.md) takes it, beside the text as multipart/alternative; empty by default: no HTML |

## Example

The fields named at the call:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;


int main() {
    encoding::email m({
        .from    = "alice@example.com",
        .to      = {"bob@example.org", "Carol <carol@example.net>"},
        .cc      = {"dave@example.com"},
        .subject = "Hello",
        .text    = "Straight to your server."
    });
    m.set_date(time::datetime::from_unix(1791203400, time::zone::utc()));
    m.set_message_id("1@example.com");
    println("{}", m.to_string());
}
```

Output:

```text
Date: Mon, 05 Oct 2026 12:30:00 +0000
Message-ID: <1@example.com>
From: alice@example.com
To: bob@example.org, Carol <carol@example.net>
Cc: dave@example.com
Subject: Hello
MIME-Version: 1.0
Content-Type: text/plain; charset=utf-8

Straight to your server.
```

The fields set one after another, the message made from them:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    encoding::email::fields draft;
    draft.from = "alice@example.com";
    draft.to = {"bob@example.org"};
    draft.bcc = {"archive@example.com"};
    draft.subject = "Report";
    draft.text = "The numbers are in.";
    draft.html = "<p>The numbers are <b>in</b>.</p>";

    encoding::email m(draft);
    println("{} | {} | {}", m.from()->addr(), m.bcc().front().addr(), m.body().content_type());

    encoding::email only_to({.to = {"bob@example.org"}});
    println("{} | {}", only_to.from().has_value(), only_to.has_header("Subject"));
}
```

Output:

```text
alice@example.com | archive@example.com | multipart/alternative
false | false
```

The positional constructor, for the common case of one text:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    encoding::email m("alice@example.com", {"bob@example.org"}, "Hello", "Straight to your server.");
    println("{} | {} | {}", m.from()->addr(), m.to().front().addr(), m.subject());
}
```

Output:

```text
alice@example.com | bob@example.org | Hello
```

## See also

- [email](email/email.md): the constructor that takes them
- [email](email/README.md)
