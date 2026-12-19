//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/crypto/age.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN), and the format's parts its
// source and the white-box tests call
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/crypto/detail/age_format.h>
#include <sgcl/crypto/detail/field25519.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::age {
    namespace detail {
        using namespace sgcl::crypto::detail;
        using namespace sgcl::crypto::detail::age;

        inline constexpr std::string_view x25519_label = "age-encryption.org/v1/X25519";
        inline constexpr std::string_view ed25519_label = "age-encryption.org/v1/ssh-ed25519";
        inline constexpr std::string_view rsa_label = "age-encryption.org/v1/ssh-rsa";
        inline constexpr std::string_view scrypt_label = "age-encryption.org/v1/scrypt";

        SGCL_INLINE_HOT span<const byte> view(const void* p, size_t n) noexcept {
            return span<const byte>(static_cast<const byte*>(p), n);
        }

        SGCL_INLINE_HOT span<const byte> view(std::string_view s) noexcept {
            return view(s.data(), s.size());
        }

        inline error malformed(const std::string& why) {
            return error(errc::malformed, string(why));
        }

        // SSH's wire encoding (RFC 4251 §5): a string is its length (32 bits,
        // big-endian) and its bytes; an mpint the same of the number's
        // big-endian bytes, a zero first when the top bit is set
        SGCL_API void ssh_string(Bytes& out, const unsigned char* p, size_t n);

        SGCL_API void ssh_mpint(Bytes& out, const unsigned char* p, size_t n);

        struct WireReader {
            const unsigned char* p;
            size_t n;

            SGCL_API bool string(const unsigned char*& s, size_t& len) noexcept;
        };

        // The X25519 u of an Ed25519 public key: (1 + y) / (1 - y) (RFC 7748
        // §4.1's map), what ssh-ed25519's stanzas are made to
        inline void ed25519_to_x25519(const unsigned char* ed, unsigned char* u) noexcept {
            const Fe y = fe_from_bytes(ed);
            const Fe one = fe_one();
            fe_to_bytes(u, fe_mul(fe_add(one, y), fe_invert(fe_sub(one, y))));
        }

        // The first four bytes of SHA-256 of a key's wire encoding, in
        // unpadded base64: an SSH stanza's tag
        inline std::string ssh_tag(const Bytes& wire) {
            const auto d = sha256::of(view(wire.data(), wire.size()));
            return base64(reinterpret_cast<const unsigned char*>(d.data()), 4);
        }

        inline secret_bytes derive(const unsigned char* salt, size_t salt_size, const unsigned char* ikm, size_t ikm_size, std::string_view info) {
            return hkdf<sha256>::derive(view(salt, salt_size), view(ikm, ikm_size), view(info), 32);
        }

        // The file key sealed under a wrap key with a zero nonce: a body of 32 bytes
        SGCL_API Bytes wrap(const secret_bytes& key, const unsigned char* file_key);

        SGCL_API bool unwrap(const secret_bytes& key, const Bytes& body, unsigned char* file_key);

        SGCL_API bool all_zero(const unsigned char* p, size_t n) noexcept;

        // The decimal work factor of an scrypt stanza: 1..30, no leading zero
        SGCL_API int work_factor(std::string_view s) noexcept;

        SGCL_API secret_bytes scrypt_key(span<const byte> passphrase, const unsigned char* salt, int factor);

    }

    namespace detail {
        // The file key out of a header's stanzas with an identity or a
        // passphrase
        struct Unwrapper {
            static Stanza stanza(const recipient& r, const unsigned char* file_key) {
                return r._stanza(file_key);
            }

            // recipient::parse on a view (the fuzz harness reads from its
            // own buffer, not a managed copy)
            static expected<recipient, error> recipient_from(std::string_view t) {
                return recipient::_parse(t);
            }

            // The stanzas of a header read from the bytes at header: 1
            // unwrapped, 0 no stanza for it, -1 an error with why
            SGCL_API static int with_identity(const identity& id, const unsigned char* header, span<const StanzaAt> stanzas, unsigned char* file_key,
                                              error& why);

            SGCL_API static int with_passphrase(span<const byte> passphrase, int max_factor, const unsigned char* header,
                                                span<const StanzaAt> stanzas, unsigned char* file_key, error& why);
        };

        // The header and the payload's nonce and key of a new file
        struct NewFile {
            unsigned char file_key[16];
            unsigned char nonce[16];
            std::string header;

            NewFile() noexcept {
                random::fill(span<byte>(reinterpret_cast<byte*>(file_key), 16));
                random::fill(span<byte>(reinterpret_cast<byte*>(nonce), 16));
            }

            ~NewFile() {
                secure_zero(file_key, sizeof file_key);
            }
        };

        inline void begin(NewFile& f, const std::vector<Stanza>& stanzas) {
            f.header = write_header(stanzas, f.file_key);
        }

        SGCL_API std::vector<Stanza> stanzas_of(const vector<recipient>& to, const unsigned char* file_key);

        SGCL_API Stanza passphrase_stanza(span<const byte> passphrase, int factor, const unsigned char* file_key);

        // A file in memory decrypted with whatever unwraps its file key
        template<class Unwrap>
        expected<vector<byte>, error> decrypt_all(span<const byte> file, Unwrap&& unwrap_key) {
            const unsigned char* p = bytes(file.data());
            size_t n = file.size();
            Bytes binary;
            std::string why;
            if (is_armored(p, n)) {
                if (!dearmor(p, n, binary, why)) {
                    return unexpected(malformed(why));
                }
                p = binary.data();
                n = binary.size();
            }
            Header h;
            const int r = read_header(p, n, h, why);
            if (r <= 0) {
                return unexpected(malformed(r == 0 ? "age: the header has no end" : why));
            }
            unsigned char file_key[16];
            error failed;
            const int u = unwrap_key(p, h.stanzas, file_key, failed);
            if (u <= 0) {
                return unexpected(u < 0 ? failed : error(errc::authentication, string("age: no identity matched any of the file's recipients")));
            }
            unsigned char mac[32];
            header_mac(file_key, p, h.mac_end, mac);
            if (!constant_time::equal(view(mac, 32), view(h.mac, 32))) {
                secure_zero(file_key, sizeof file_key);
                return unexpected(error(errc::authentication, string("age: the header's MAC does not match")));
            }
            if (n - h.size < 16) {
                secure_zero(file_key, sizeof file_key);
                return unexpected(malformed("age: the payload's nonce is missing"));
            }
            const auto key = payload_key(file_key, p + h.size);
            secure_zero(file_key, sizeof file_key);
            // the chunks opened in place into the result, sized from the
            // payload's length (no buffer between, no copy after)
            const unsigned char* c = p + h.size + 16;
            const size_t len = n - h.size - 16;
            const size_t chunks = payload_chunks(len);
            if (chunks == 0) {
                return unexpected(error(errc::authentication, string("age: the payload ends before its last chunk")));
            }
            vector<byte> out;
            sgcl::detail::VectorOverwrite::resize(out, len - chunks * tag_size);
            if (!open_payload(key, c, len, chunks, reinterpret_cast<unsigned char*>(out.data()), why)) {
                // the chunks opened before the one that failed zeroed with
                // the result let go of (package 1426)
                secure_zero(out.data(), out.size());
                return unexpected(error(errc::authentication, string(why)));
            }
            return out;
        }

        SGCL_API vector<byte> encrypt_all(span<const byte> plaintext, const std::vector<Stanza>& stanzas, NewFile& f, bool armored);

        // The stanzas of a file to write, when its header fits the most a
        // reader takes (max_header): so many recipients that it would not is
        // std::invalid_argument, never a file decrypt refuses
        SGCL_API std::vector<Stanza> fitting(std::vector<Stanza> stanzas);

        SGCL_API std::vector<Stanza> stanzas_of(const vector<recipient>& to, const unsigned char* file_key);
    }
}

namespace sgcl::inline v1::crypto::age {
    namespace detail {
        // The state of an age::reader, the managed object its handles share
        // (DESIGN 866): made once, in the reader's constructor; the handle's
        // operations and the io::reader of a handle (its table) call it.
        // Its secrets — the identity or the passphrase, the opener's
        // payload key — are let go of (zeroed by their own types) when the
        // stream's work ends: the identity and the passphrase once the
        // header is read, all of them at the stream's end, its first error
        // (the file's or the source's) or close (let_go), never left to the
        // collector's sweep (RULES 3.17). Its buffers are managed memory
        // (StreamBytes, the block), so that a reader the program leaves
        // before its end keeps nothing the collector's trigger does not see
        // (RULES 3.2, DESIGN 871)
        struct ReaderState {
            io::reader in;
            // plain: the identity, a key (a secret its holder zeroes, RULES 3.17), let go of when the header is read (DESIGN 871, 886)
            optional<identity> id;             // until the header is read
            optional<error> failed;            // the file's first failure, every later read's
            optional<io::error> source_failed; // the source's first error, every later read's
            optional<secret_bytes> passphrase; // until the header is read
            int max_work_factor = 22;
            // the header and the nonce, while they come: freed once they
            // are read (at most max_header and a read's bytes)
            StreamBytes head;
            optional<StreamOpener> opener;
            // the plaintext of the chunks opened and not yet handed out (a
            // chunk in a stream's read, which feeds only when it is
            // empty): its block zeroed over its whole room wherever it is
            // let go of — at close, at the read that finds the stream ended
            // or failed with nothing left to hand out (drop_buffers), by the
            // destructor where the stream was left unfinished, and by a
            // growth (stream_room_zeroed) — once a stream, not once a chunk:
            // the chunks handed out lie in it while it lives, each written
            // over by the next (package 1426)
            StreamBytes plain;
            size_t at = 0;                     // the next byte of plain to hand out
            bool ended = false;
            bool closed = false;               // close(): every later read answers io::errc::closed
            // what an async read of in reads into: a managed block of half a
            // page (RULES 3.6), so that the read's slice holds it across the
            // wait, made by the first async read and kept to the stream's
            // end; the format's chunks are fed through it in pieces. read()
            // reads into a buffer the thread lends instead (age.cpp), so a
            // reader read only so never makes one
            static constexpr size_t AsyncBlock = 32 * 1024;
            tracked_ptr<array<byte, AsyncBlock>> block;
            size_t mac_line = SIZE_MAX;        // where "\n---", the MAC line, begins in head, once it came
            bool first_line = false;           // the first line came (read once, so that what is no age file fails at it)
            bool mac_line_ended = false;       // the MAC line came whole
            bool header_read = false;          // header read from head (once, when its MAC line ended)
            Header header;

            ReaderState() = default;   // a test feeds one on its stack (tests/crypto/age.cpp)

            explicit ReaderState(const io::reader& source)
            : in(source) {
            }

            ReaderState(const ReaderState&) = delete;
            ReaderState& operator=(const ReaderState&) = delete;

            // In the sweep of a reader left unfinished: plain's bytes read
            // and zeroed, its buffer dying in the same sweep (the read of a
            // child that nothing else destroys, docs/sgcl/core/README.md
            // rule 5)
            ~ReaderState() {
                wipe_plain();
            }

            // plain's block zeroed over its room: what is handed out and
            // what is not, before the block is let go of
            void wipe_plain() noexcept {
                if (plain.capacity() != 0) {
                    secure_zero(stream_data(plain), plain.capacity());
                }
            }

            // What a value made of a reader calls (the table, age.cpp), and
            // the handle's operations: the state is held by a tracked_ptr
            // then, the async form's task holds it
            SGCL_API expected<size_t, io::error> read(span<byte> out);

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

            SGCL_API static async::task<expected<size_t, io::error>> co_read(tracked_ptr<ReaderState> s, slice<byte> out) noexcept;

            // The stream's work ended by the program: the secrets let go of,
            // the buffers zeroed and freed; in stays open. A second close
            // does nothing
            SGCL_API expected<void, io::error> close() noexcept;

            SGCL_API async::task<expected<void, io::error>> async_close() noexcept;

            SGCL_API static async::task<expected<void, io::error>> co_close(tracked_ptr<ReaderState> s) noexcept;

            // The secrets let go of: the stream's work has ended (its end, an error, close)
            void let_go() noexcept {
                id.reset();
                passphrase.reset();
                opener.reset();
            }

            void fail(error e) {
                failed = std::move(e);
                let_go();
            }

            // The source failed: its error kept for every later read, the
            // secrets let go of as at the file's own failure
            void fail_source(const io::error& e) {
                source_failed = e;
                let_go();
            }

            // The stream's work ended (it failed or reached its end) and its
            // last plaintext byte is handed out: its buffers freed now, not
            // when the sweep comes to the state (a state of plain memory the
            // collector does not count); every later read answers from
            // failed or ended before it would read into block
            void drop_buffers() noexcept {
                if (!plain.empty()) {
                    return;   // plaintext still to hand out
                }
                wipe_plain();
                StreamBytes().swap(plain);
                StreamBytes().swap(head);
                block = nullptr;
            }

            // close(): what was not handed out zeroed, every buffer freed
            void drop_all_buffers() noexcept {
                plain.clear();   // zeroed by drop_buffers, its whole room
                at = 0;
                drop_buffers();
            }

            // Whether the header's bytes so far, d[0, n) (head, or the first
            // piece read in place), the bytes from `old` on new, are worth reading:
            // its first line came (read once, to refuse what is no age file
            // at once), its MAC line (a line beginning "---") came and ended,
            // or head is past max_header (read_header refuses it then). Each
            // byte is looked at a bounded number of times, so that a stream
            // of tiny reads costs a reading or two of the header, not one a read
            bool header_may_end(const unsigned char* d, size_t n, size_t old) noexcept {
                bool now = false;
                if (!first_line && old < n && std::memchr(d + old, '\n', n - old)) {
                    first_line = true;
                    now = true;
                }
                if (mac_line == SIZE_MAX) {
                    for (size_t i = old < 3 ? 0 : old - 3; i < n;) {
                        const void* nl = std::memchr(d + i, '\n', n - i);
                        if (!nl) {
                            break;
                        }
                        i = size_t(static_cast<const unsigned char*>(nl) - d);
                        if (n - i < 4) {
                            break;   // the line's start, its "---" yet to come
                        }
                        if (d[i + 1] == '-' && d[i + 2] == '-' && d[i + 3] == '-') {
                            mac_line = i;
                            break;
                        }
                        ++i;
                    }
                }
                if (mac_line != SIZE_MAX) {
                    const size_t from = old > mac_line + 4 ? old : mac_line + 4;
                    if (from < n && std::memchr(d + from, '\n', n - from)) {
                        mac_line_ended = true;
                        return true;
                    }
                }
                return now || n >= max_header;
            }

            // The bytes read from the stream: the header first, then the payload
            void feed(const unsigned char* p, size_t n) {
                if (failed) {
                    return;
                }
                std::string why;
                if (!opener) {
                    // the first piece read in place while head is empty (a
                    // file's header and nonce come whole in its first read,
                    // as a rule): head keeps only what must wait for more,
                    // at the same offsets, so what was found in place holds
                    const bool in_place = head.empty();
                    const size_t old = head.size();
                    if (!in_place) {
                        stream_append(head, p, n);
                    }
                    const unsigned char* d = in_place ? p : stream_data(head);
                    const size_t size = in_place ? n : head.size();
                    auto wait = [&] {
                        if (in_place) {
                            stream_append(head, p, n);
                        }
                    };
                    if (!header_read) {
                        if (!header_may_end(d, size, old)) {
                            wait();   // more of the header
                            return;
                        }
                        const int r = read_header(d, size, header, why);
                        if (r < 0) {
                            fail(malformed(why));
                            return;
                        }
                        if (r == 0) {
                            if (mac_line_ended) {   // the MAC line came whole and the header does not end at it
                                fail(malformed("age: the header does not end at its MAC line"));
                                return;
                            }
                            wait();
                            return;
                        }
                        header_read = true;
                    }
                    const Header& h = header;
                    if (size < h.size + 16) {
                        wait();   // more of the nonce
                        return;
                    }
                    unsigned char file_key[16];
                    error e;
                    const int u = passphrase ? Unwrapper::with_passphrase(passphrase->as_span(), max_work_factor, d, h.stanzas, file_key, e)
                                             : Unwrapper::with_identity(*id, d, h.stanzas, file_key, e);
                    id.reset();
                    passphrase.reset();
                    if (u <= 0) {
                        fail(u < 0 ? e : error(errc::authentication, string("age: no identity matched any of the file's recipients")));
                        return;
                    }
                    unsigned char mac[32];
                    header_mac(file_key, d, h.mac_end, mac);
                    if (!constant_time::equal(view(mac, 32), view(h.mac, 32))) {
                        secure_zero(file_key, sizeof file_key);
                        fail(error(errc::authentication, string("age: the header's MAC does not match")));
                        return;
                    }
                    opener.emplace(payload_key(file_key, d + h.size));
                    secure_zero(file_key, sizeof file_key);
                    // the payload's first bytes, read with the header, pushed
                    // from where they lie; head freed after
                    const size_t from = h.size + 16;
                    header = Header();
                    const bool pushed = opener->push(d + from, size - from, plain, why);
                    StreamBytes().swap(head);
                    if (!pushed) {
                        fail(error(errc::authentication, string(why)));
                    }
                    return;
                }
                // rules-lint: ok no secret: plain takes the payload's plaintext (the user's data, a vector<byte> by the module's rule) and why an
                // error text; the passphrase went to Unwrapper::with_passphrase from passphrase (secret_text), reset above, the file key to a stack array zeroed
                if (!opener->push(p, n, plain, why)) {
                    fail(error(errc::authentication, string(why)));
                }
            }

            // The stream ended: the last chunk checked, the secrets let go of
            void finish() {
                if (failed) {
                    return;
                }
                std::string why;
                if (!opener) {
                    fail(malformed(head.empty() ? "age: an empty stream" : "age: the stream ends inside the header"));
                    return;
                }
                if (!opener->finish(plain, why)) {
                    fail(error(errc::authentication, string(why)));
                    return;
                }
                ended = true;
                let_go();
            }

            size_t hand_out(span<byte> out) noexcept {
                const size_t n = std::min(out.size(), plain.size() - at);
                if (n != 0) {
                    sgcl::detail::copy_bytes(out.data(), plain.data() + at, n);
                    at += n;
                }
                if (at == plain.size()) {
                    plain.clear();   // its bytes stay in the block, zeroed where it is let go of
                    at = 0;
                }
                return n;
            }
        };
    }
}

namespace sgcl::inline v1::crypto::age {
    namespace detail {
        // The state of an age::writer, the managed object its handles share
        // (DESIGN 866). Its secret, the sealer (the payload key and the
        // plaintext of a chunk not yet sealed, zeroed by its own type), is
        // let go of at close or at out's first error; a writer never closed
        // keeps it until the collector takes the state. Its buffers are
        // managed memory (StreamBytes: pending, the sealer's), which the
        // collector's trigger counts (RULES 3.2, DESIGN 871)
        struct WriterState {
            io::writer out;
            optional<StreamSealer> sealer;
            // the bytes sealed and not yet written out (the header at first,
            // then at most a write's worth of chunks)
            StreamBytes pending;
            optional<io::error> failed;   // out's first error: every later write and close returns it
            bool closed = false;

            explicit WriterState(const io::writer& sink)
            : out(sink) {
            }

            WriterState(const WriterState&) = delete;
            WriterState& operator=(const WriterState&) = delete;

            // The header and the payload's key of a new file
            SGCL_API void start(NewFile& f, const std::vector<Stanza>& s);

            // What a value made of a writer calls (the table, age.cpp), and
            // the handle's operations
            SGCL_API expected<size_t, io::error> write(span<const byte> data);

            SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept;

            SGCL_API expected<void, io::error> close();

            SGCL_API async::task<expected<void, io::error>> async_close() noexcept;

            SGCL_API static async::task<expected<size_t, io::error>> co_write(tracked_ptr<WriterState> s, slice<const byte> data) noexcept;

            SGCL_API static async::task<expected<void, io::error>> co_close(tracked_ptr<WriterState> s) noexcept;

            SGCL_API static async::task<optional<io::error>> co_drain(tracked_ptr<WriterState> s) noexcept;

            // What one piece of the synchronous write can leave in pending:
            // two sealed chunks (age.cpp, write)
            static constexpr size_t PieceRoom = 2 * (chunk_size + tag_size);

            // pending written out: emptied, its block kept for the next
            // piece — the synchronous write reserves it exactly for what a
            // piece seals (age.cpp, write) — and freed when the stream is
            // closed (nothing more comes into it) or the block is larger
            // than twice a piece's room, which only a block that also held a
            // header about as long as three sealed chunks is (reserve rounds
            // up to whole pages): the next piece then makes a piece's block,
            // once
            void let_go_of_pending() noexcept {
                if (closed || pending.capacity() > 2 * PieceRoom) {
                    StreamBytes().swap(pending);
                } else {
                    pending.clear();
                }
            }

            // out failed: its error kept for every later write and close
            // (RULES §4 "Errors"), the sealer let go of (the payload key and
            // the plaintext it held, zeroed), pending freed: the stream's
            // work ends here, nothing more is written
            void fail(const io::error& e) {
                failed = e;
                sealer.reset();
                StreamBytes().swap(pending);
            }

            optional<io::error> check(const char* op) const {
                if (failed) {
                    return *failed;
                }
                if (closed) {
                    return io::error(io::errc::closed, string(op));
                }
                return nullopt;
            }

            SGCL_API optional<io::error> drain();
        };
    }
}
