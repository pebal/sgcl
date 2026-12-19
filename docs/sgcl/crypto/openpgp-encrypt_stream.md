[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::encrypt_stream

```cpp
expected<void, io::error> encrypt_stream(const io::reader& in, const io::writer& out,
                                         const vector<certificate>& to,
                                         const encrypt_options& o = {});
```

Reads `in` to its end and writes to `out` the message [encrypt](openpgp-encrypt.md) would make of it, for data of any
size: the PKESKs, then SEIPD v2 in partial-length parts, its chunks of 64 KiB sealed as they fill, armored as it goes
when `o.armor` asks. What `out` has is a whole message only when the call succeeds.

## How it works

One chunk of the data, its part of the packet and the armor's line are held at a time, whatever the size of the
data: memory of one chunk. One read of 64 KiB at a time from `in`; one AEAD call a chunk; the recipients' key
exchanges once at the start.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the data, read to its end |
| `out` | where the message is written |
| `to` | the recipients' certificates, at least one |
| `o` | the armor, the AEAD and the file name; [encrypt_options](openpgp-encrypt_options.md) |

## Return value

Nothing, or an [io::error](../io/error/README.md): the error of `in` or `out`, or one whose code is
[errc::invalid_key](errc.md) for no recipient or a certificate that cannot take the message.

## Complexity

Linear in the size of the data.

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
    data.write(vector<byte>(1 << 20));
    io::buffer message;
    auto r = crypto::openpgp::encrypt_stream(data, message, {key.public_certificate()});
    println("{}", r.has_value());

    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(key.clone());
    io::buffer back;
    crypto::openpgp::decrypt_stream(message, back, keys);
    println("{} bytes", back.size());
}
```

Output:

```text
true
1048576 bytes
```

## See also

- [decrypt_stream](openpgp-decrypt_stream.md): the reverse
- [encrypt](openpgp-encrypt.md): in memory
- [sgcl::crypto::openpgp](openpgp.md)
