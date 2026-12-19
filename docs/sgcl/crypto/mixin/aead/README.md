[sgcl](../../../README.md) › [crypto](../../README.md)

# sgcl::crypto::mixin::aead\<D\>

```cpp
#include <sgcl/crypto/mixin/aead.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::mixin {
    template<class D>
    class aead;
}
```

`mixin::aead<D>` is the provider of [family::aead](../../family/aead.md), the forms every authenticated cipher of
the module shares, [aes_gcm](../../aes_gcm/README.md), [aes_gcm_siv](../../aes_gcm_siv/README.md),
[aes_ccm](../../aes_ccm/README.md), [aes_ocb](../../aes_ocb/README.md), [aes_siv](../../aes_siv/README.md),
[chacha20_poly1305](../../chacha20_poly1305/README.md) and [xchacha20_poly1305](../../xchacha20_poly1305/README.md):
what Go's `cipher.AEAD` is. Each declares the family in its own `families` line, and [the family's
page](../../family/aead.md) says how a function takes any of them; the provider declares nothing. **Seal** encrypts
a plaintext and appends a tag that authenticates it together with additional data sent in the clear; **open** checks
the tag and gives the plaintext back, or an error when anything (the ciphertext, the tag, the nonce, the additional
data or the key) is not what was sealed. Each comes in two forms, into a new `vector<byte>` or into a buffer the
caller gives, with nothing allocated, and each with and without additional data.

The class supplies the two operations on raw bytes and the sizes (`nonce_size`, `tag_size`, `max_plaintext_size`);
the mixin checks the contract and gives the forms. Sealed data is the ciphertext followed by the tag,
`plaintext.size() + tag_size` bytes, as Go's `Seal` with a nil `dst` makes it; aes_siv's is the tag, its synthetic
IV, followed by the ciphertext, as RFC 5297 §6 writes it. The nonce is not in it: the program sends or stores the
nonce beside it, or uses [xchacha20_poly1305::seal_random](../../xchacha20_poly1305/seal_random.md), which writes it
in front.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **What the class gives**, by name, the provider its friend: `_name`, the prefix of its messages; its two operations
  on raw bytes, `_seal` and `_open`; `tag_size`, or `_tag_bytes()` where the tag's length is the object's (aes_ccm,
  aes_ocb); `nonce_size`, or `_nonce_fits(n)` and the text `_nonce_sizes` where a nonce may have several lengths;
  `max_plaintext_size`, or `_max_plaintext_for(n)` where it depends on the nonce's length; `max_aad_size` where the
  additional data has a limit; `_tag_first` where the tag comes in front (aes_siv), `_inputs_apart` where the class
  reads the nonce or the additional data after it has written; and `_check()`, which refuses a key moved from.
  `_open` leaves the `n` bytes of `out` zero on a mismatch: the provider returns the error and touches nothing. The
  class declares [family::aead](../../family/aead.md) in its own line.
- **An empty base.** The class keeps its size, its layout and its own copy, deleted or defaulted. The provider's
  default constructor is public, its copy constructor and assignment protected: it is copied only with its class,
  never taken by value apart from it.
- **The contract**, a broken one being an exception, as everywhere in the library: the nonce is exactly `nonce_size`
  bytes, or for [aes_ccm](../../aes_ccm/README.md) any of 7 to 13, for [aes_ocb](../../aes_ocb/README.md) any of 1
  to 15 and for [aes_siv](../../aes_siv/README.md) any length, an empty one its deterministic form
  (`invalid_argument`); the output of `seal_to` holds the plaintext and the tag, the output of `open_to` the sealed
  data less the tag (`length_error`); a plaintext is at most `max_plaintext_size` bytes (for aes_ccm, what its
  nonce's length leaves room for; aes_siv has no limit) (`length_error`); the additional data is at most
  `max_aad_size` bytes where the class has that limit ([aes_gcm_siv](../../aes_gcm_siv/README.md): 2^36, RFC 8452 §6;
  [aes_ocb](../../aes_ocb/README.md): 2^36 − 1) (`length_error`); an object moved from holds no key (`logic_error`).
- **A failed open is a value.** `open` and `open_to` give [errc::authentication](../../errc.md) ("message
  authentication failed") for every kind of mismatch, for sealed data shorter than a tag and for sealed data longer
  than `max_plaintext_size + tag_size` or with additional data longer than `max_aad_size`, and say nothing more:
  which bytes were wrong is not an answer an attacker may have. Seal refuses a plaintext that long with
  `length_error`: a length the program chose is a broken contract, a length that came with the data is a forgery. Go
  panics on both.
- **In place.** `out` may be the input itself, the same first byte, and the work is done in place:
  `seal_to(buffer, nonce, buffer.as_slice(0, n))` with room for the tag after the text,
  `open_to(buffer, nonce, buffer)`. Any other overlap of `out` and the input is `invalid_argument`, as Go panics on
  it: a copy shifted by a few bytes would read what it has just written. `out` may lie over the nonce or the
  additional data (a record of the additional data, the nonce and the sealed data opened into a buffer that begins at
  the record): every AEAD of the module reads them before it writes the first byte, but aes_siv, whose open runs the
  cipher into `out` before S2V reads the nonce and the additional data: its `out` lies apart from both
  (`invalid_argument`).
- **Nothing of a forgery is ever left.** Open computes the tag over the ciphertext and compares it in constant
  time, before the first byte is decrypted; when the tag does not match, the bytes `open_to` would have written are
  set to zero and nothing else of `out` is touched. [aes_gcm_siv](../../aes_gcm_siv/README.md),
  [aes_ccm](../../aes_ccm/README.md), [aes_ocb](../../aes_ocb/README.md) and [aes_siv](../../aes_siv/README.md)
  authenticate the plaintext, so they decrypt
  first and zero what they wrote when the tag does not match: the same zeros in `out`. A program that ignores the error reads zeros, neither the
  attacker's text nor the ciphertext; opened in place, the ciphertext is zeroed too. This costs a second pass over
  the data on open (the tag first, then the decryption), which one-pass implementations save by writing the
  plaintext first and wiping it on failure.
- **The plaintext of `open` is the user's data**, not key material: a managed `vector<byte>`, as `seal` gives the
  ciphertext, which the collector frees in its time and nobody zeroes. [secret_bytes](../../secret_bytes/README.md) is for
  keys, derived secrets, private keys' exports and passwords. A plaintext that must not stay in memory (a key
  unwrapped, a password) is opened with `open_to` into a buffer the program clears with
  [secure_zero](../../secure_zero.md) when done; a `secret_bytes` of the plaintext's length is one, given as it is,
  `open_to(s, ...)`.
- **`[[nodiscard]]`** on `open` and `open_to`: a dropped result of a verification is a hole, so the compiler warns
  about it, which the library does not do elsewhere.
- **One object, any number of threads.** The functions are `const` and keep nothing between calls: one key object
  seals and opens from any number of threads at once.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The AEAD that carries the provider and names itself as the argument (`class aes_gcm : public mixin::aead<aes_gcm>`). It declares `nonce_size`, `tag_size` and `max_plaintext_size` (and `max_aad_size` where the additional data has a limit; aes_siv, whose nonce has any length and whose plaintext has no limit, `tag_size` alone), and the two operations on raw bytes the mixin calls. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public; the copy constructor and the copy assignment protected: the provider is copied only with its class |
| [seal](seal.md) | encrypts and authenticates into a new vector: the ciphertext and the tag |
| [open](open.md) | checks the tag and decrypts into a new vector, or `errc::authentication` |
| [seal_to](seal_to.md) | encrypts and authenticates into the caller's buffer, in place too |
| [open_to](open_to.md) | checks the tag and decrypts into the caller's buffer, in place too |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// An AEAD of the program: chacha20_poly1305 with every message bound to the protocol's label, which
// goes in front of the additional data. The class gives the sizes and the two operations on raw bytes;
// the provider gives seal, open, seal_to and open_to, with their checks.
class labelled_aead
    : public crypto::mixin::aead<labelled_aead> {
public:
    using families = sgcl::families<crypto::family::aead>;

    static constexpr size_t nonce_size = crypto::chacha20_poly1305::nonce_size;
    static constexpr size_t tag_size = crypto::chacha20_poly1305::tag_size;
    static constexpr uint64_t max_plaintext_size = crypto::chacha20_poly1305::max_plaintext_size;

    labelled_aead(const vector<byte>& key, const string& label) : _cipher(key), _label(label) {}
    labelled_aead(labelled_aead&&) = delete;  // no object moved from, so _check has nothing to refuse

private:
    friend class crypto::mixin::aead<labelled_aead>;
    static constexpr const char* _name = "labelled_aead";

    void _check() const {}

    void _seal(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad,
               size_t aad_size, unsigned char* out) const noexcept {
        vector<byte> sealed = _cipher.seal(bytes(nonce, nonce_size), bytes(in, n), labelled(aad, aad_size));
        write(sealed, out);
    }

    bool _open(const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag,
               const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
        vector<byte> sealed = bytes(in, n);
        sealed.append_range(bytes(tag, tag_size));
        auto opened = _cipher.open(bytes(nonce, nonce_size), sealed, labelled(aad, aad_size));
        if (!opened) {
            for (size_t i : range(n)) {
                out[i] = 0;  // nothing of a forgery is left
            }
            return false;
        }
        write(*opened, out);
        return true;
    }

    vector<byte> labelled(const unsigned char* aad, size_t n) const {
        vector<byte> v(_label.as_span().begin(), _label.as_span().end());
        v.append_range(bytes(aad, n));
        return v;
    }

    static vector<byte> bytes(const unsigned char* p, size_t n) {
        vector<byte> v(n);
        for (size_t i : range(n)) {
            v[i] = byte(p[i]);
        }
        return v;
    }

    static void write(const vector<byte>& v, unsigned char* out) {
        for (size_t i : range(v.size())) {
            out[i] = static_cast<unsigned char>(v[i]);
        }
    }

    crypto::chacha20_poly1305 _cipher;
    string _label;
};

int main() {
    vector<byte> key =
        encoding::hex::decode("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    vector<byte> nonce = encoding::hex::decode("404142434445464748494a4b");
    labelled_aead chat(key, "chat v1");
    labelled_aead files(key, "files v1");  // the same key, another protocol
    string text = "attack at dawn";
    string header = "to: hq";  // sent in the clear, but authenticated
    auto sealed = chat.seal(nonce, text.as_span(), header.as_span());
    println("{} bytes, {}", sealed.size(),
            string(chat.open(nonce, sealed, header.as_span()).value()));
    println("{}", files.open(nonce, sealed, header.as_span()).error().message());
}
```

Output:

```text
30 bytes, attack at dawn
message authentication failed
```

## See also

- [family::aead](../../family/aead.md): the contract, and how a function takes any AEAD
- [the mixins of crypto](../README.md)
- [aes_gcm](../../aes_gcm/README.md), [chacha20_poly1305](../../chacha20_poly1305/README.md),
  [xchacha20_poly1305](../../xchacha20_poly1305/README.md), [aes_siv](../../aes_siv/README.md): classes that carry the
  mixin
- [nonce_counter](../../nonce_counter/README.md): nonces that never repeat under one key
- [error](../../error/README.md): the error of a failed open
- [The module](../../README.md)
