[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::decrypt_stream

```cpp
expected<void, io::error> decrypt_stream(const io::reader& in, const io::writer& out,
                                         const vector<secret_key>& keys);
```

Reads a message from `in`, armored or binary, and writes its plaintext to `out` for one of `keys`. A SEIPD v2 message,
compressed or not, is written chunk by chunk as each chunk authenticates: what `out` has is authentic as far as it
goes, and whole only when the call succeeds; a message cut short or changed is an error after the chunks before it were
written. A SEIPD v1
message (read only) has one check, its MDC, at its end: it is held whole, at most 64 MiB, and nothing is written before
the check; a larger one is [errc::unsupported](errc.md) here and read by [decrypt](openpgp-decrypt.md). Signatures
inside are not checked here: a signed message is [decrypt](openpgp-decrypt.md)'s.

An armored message is read on to its tail line once its packets are read, as [decrypt](openpgp-decrypt.md) reads
it but in two cases, both of which decrypt refuses: where the data ends without padding, base64 or a line of `=`
after the packets is read and what it decodes to dropped; and a last base64 group whose padding is missing, one
`=` too many or one too few is taken. White space before the head line is skipped; a head line without its
closing dashes is [errc::malformed](errc.md) ("an armor line that is not one"). The tail line is the head line
with END for BEGIN (RFC 9580 6.2): one that is
missing, cut, of another label or without its dashes, or that does not stand on the line right after a CRC line, is
[errc::malformed](errc.md) ("armor without its end line"), and `out` may hold plaintext written before the check;
the tail line without the line feed after it is taken. White space between the base64 characters is ignored (6), and
the CRC line is not checked (6.1). Of a line of the armor only what is not base64 data or white space between it is
held, at most 4 KiB: a longer one is [errc::malformed](errc.md) ("an armor line above 4 KiB"), but for an Armor
Header, which has no limit (6.2.2) and is read past 4 KiB and ignored.

## How it works

The session key packets are read first (at most 4096, each at most 64 KiB), the session key found as
[decrypt](openpgp-decrypt.md) finds it; an anonymous PKESK to an RSA key gives candidates, and the one that opens the
first chunk is taken. Then one chunk at a time — 64 KiB as this module writes them, at most 4 MiB by the RFC's cap —
is held (twice its size and 32 bytes), opened and written. Armor is decoded as it arrives, a run of base64 whole
groups of four characters at a time, straight into the bytes the packets are read from: one pass, no copy of the
message.

Compressed data inside is decoded as it arrives, never gathered, and its literal data written as each piece decodes
(pieces of at most 32 KiB for ZIP and ZLIB, 64 KiB for BZip2). Each compressed layer holds its decoder: for ZIP and
ZLIB a state of about 14 KB and a window that starts at 4 KiB and doubles with the output up to 64 KiB; for BZip2 a
state of about 18 KB, 64 KiB of output and its block, up to 3.6 MB as the stream's block size asks (while the block
grows, briefly the old one and the new). A message nests at most 7 compressed layers, so none of this depends on the
size of the message, and the time is one decoding pass. Every block that held plaintext, a window or a block that grew
too, is zeroed before it is freed; nothing of the plaintext goes to managed memory.

Decompression of all layers together gives at most 64 times the data received so far and 16 MiB more, checked as it
decodes: data that expands ahead of what has arrived (more than 16 MiB of zeros at its start) is
[errc::malformed](errc.md) here even where the whole message would allow it; [decrypt](openpgp-decrypt.md), which
counts the whole message, reads such a message.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the message, read to its end; an armored one to its tail line |
| `out` | where the plaintext is written |
| `keys` | the secret keys to try |

## Return value

Nothing, or an [io::error](../io/error/README.md): the error of `in` or `out`, or one whose code is crypto's, as
[decrypt](openpgp-decrypt.md)'s errors are; [errc::malformed](errc.md) also for compressed data that decodes to more
than 64 times the data received so far and 16 MiB; `io::errc::closed` when a key of `keys` was closed
([secret_key::close](openpgp-secret_key/close.md)), before anything is read.

## Complexity

Linear in the size of the message.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    io::buffer data;
    data.write(vector<byte>(200000));
    io::buffer message;
    crypto::openpgp::encrypt_stream(data, message, {key.public_certificate()},
                                    {.armor = false});

    // the last 100 bytes lost on the way
    io::buffer cut;
    cut.write(message.data().subslice(0, message.size() - 100));
    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(key.clone());
    io::buffer out;
    auto r = crypto::openpgp::decrypt_stream(cut, out, keys);
    println("{}", r.error().message());
    println("{} bytes written before the error", out.size());
}
```

Output:

```text
sgcl::crypto::openpgp::decrypt_stream a packet body cut short: malformed data
196598 bytes written before the error
```

## See also

- [encrypt_stream](openpgp-encrypt_stream.md): the reverse
- [decrypt](openpgp-decrypt.md): in memory, with the signatures
- [sgcl::crypto::openpgp](openpgp.md)
