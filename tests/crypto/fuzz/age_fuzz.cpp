//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::age on any bytes. The input as a file (binary or armored) is
// decrypted with a fixed identity and a passphrase (a work factor of at most
// 4, so that scrypt stays cheap) and read through age::reader in pieces of
// the input's sizes: nothing crashes, the one-shot and the stream agree.
// The input as a plaintext is encrypted to the identity (armored or not by
// its first byte) and decrypted back to itself, in one shot and through the
// streams; with one bit of the file flipped it does not decrypt.
//
// Modes, by bits of the first byte (DESIGN 871, the fix round):
//   bit 1  the file read again through async_read(…).wait() in the same
//          pieces: the reader's task form, its managed block fed to the
//          format in pieces of its own, agrees with read() — the same
//          bytes handed out, the same end or the same error (streaming ==
//          one-shot, any chunking)
//   bit 2  the reader closed after its first piece: close succeeds, its
//          identity, key and buffers are let go of at once, every later
//          read is io::errc::closed, a second close succeeds
//   bit 3  the input repeated to a plaintext past two chunks of 64 KiB,
//          written through age::writer in pieces of the input's sizes and
//          closed: the file decrypts to it in one shot and through both
//          read forms, across the chunks' boundaries; with a bit flipped in
//          its last two chunks it does not, and the two read forms hand
//          out the same bytes before the same error
// The fuzzing's default inputs stop at 4 KB, under a chunk: bit 3 is what
// reaches the payload's second and third chunks on every run. The memory is
// bounded per byte the library produced (sgcl_fuzz::output: the files
// written, the one-shot results, the bytes the readers handed out; the row
// crypto/age of tests/fuzz/memory_bounds.txt and its derivation).
//
//   sh tests/fuzz/run.sh tests/crypto/fuzz/age_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <sgcl/async.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/io/stream.h>
#include <src/crypto/age_state.h>   // recipient parsing on a view, the reader's state after close (the library's, DESIGN 571)

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "age_fuzz: %s\n", what);
            std::abort();
        }
    }

    const crypto::age::identity& the_identity() {
        static const crypto::age::identity id(crypto::x25519::private_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(
            "0123456789abcdef0123456789abcdef"), 32)).value());
        return id;
    }

    // What a stream handed out, and how it ended
    struct Streamed {
        std::string out;
        bool ok = false;
        error_code code;
    };

    constexpr size_t MostPiece = 8192;

    // file read through a reader in pieces of piece bytes (at most
    // MostPiece), by read() or by async_read(…).wait() into a managed block
    Streamed read_stream(const slice<const byte>& file, size_t piece, bool async_form) {
        io::buffer in(file);
        crypto::age::reader r(in, the_identity());
        tracked_ptr<array<byte, MostPiece>> block = make_tracked<array<byte, MostPiece>>();
        Streamed s;
        for (;;) {
            auto n = async_form ? r.async_read(slice<byte>(block, block->data(), piece)).wait() : r.read(span<byte>(block->data(), piece));
            if (!n) {
                s.code = n.error().code();
                return s;
            }
            if (*n == 0) {
                s.ok = true;
                return s;
            }
            sgcl_fuzz::output(*n);   // the plaintext the reader produced
            sgcl_fuzz::unmetered off;   // the harness's record, not the reader's memory
            s.out.append(reinterpret_cast<const char*>(block->data()), *n);
        }
    }

    void same(const Streamed& a, const Streamed& b, const char* what) {
        check(a.ok == b.ok && a.out == b.out && a.code == b.code, what);
    }

    // The reader closed after its first piece: everything let go of at once
    void read_then_close(const slice<const byte>& file, size_t piece) {
        io::buffer in(file);
        crypto::age::reader r(in, the_identity());
        tracked_ptr<array<byte, MostPiece>> block = make_tracked<array<byte, MostPiece>>();
        (void)r.read(span<byte>(block->data(), piece));
        check(r.close().has_value(), "close");
        const auto& st = *sgcl::detail::HandleWord::word(r);
        check(!st.id && !st.passphrase && !st.opener && !st.block && st.plain.capacity() == 0 && st.head.capacity() == 0,
              "close let go of the secrets and the buffers");
        auto after = r.read(span<byte>(block->data(), piece));
        check(!after && after.error().code() == io::make_error_code(io::errc::closed), "a read after close is closed");
        auto async_after = r.async_read(slice<byte>(block, block->data(), piece)).wait();
        check(!async_after && async_after.error().code() == io::make_error_code(io::errc::closed), "an async read after close is closed");
        check(r.close().has_value(), "a second close");
    }

    // bit 3: the input repeated past two chunks, through age::writer and back
    std::string repeated(const uint8_t* p, size_t size, size_t length) {
        sgcl_fuzz::unmetered off;   // the harness's plaintext: the library's memory alone is counted
        std::string plain;
        plain.reserve(length);
        while (plain.size() < length) {
            const size_t take = std::min(length - plain.size(), size ? size : 1);
            if (size) {
                plain.append(reinterpret_cast<const char*>(p), take);
            } else {
                plain.append(take, '\0');
            }
        }
        return plain;
    }

    void across_chunks(const uint8_t* p, size_t size, size_t piece) {
        constexpr size_t chunk = 64 * 1024;
        const size_t length = 2 * chunk + 1 + (size ? p[size - 1] : 0) * 257 % (chunk + 1);   // two chunks and a byte to three chunks and a byte
        const std::string plain = repeated(p, size, length);
        io::buffer out;
        {
            crypto::age::writer w(out, the_identity().to_recipient());
            const size_t step = piece * 331;   // 331 to 66 200 bytes: a write under a chunk, and one past it
            for (size_t at = 0; at < plain.size(); at += step) {
                const size_t n = std::min(step, plain.size() - at);
                check(w.write(span<const byte>(reinterpret_cast<const byte*>(plain.data() + at), n)).value() == n, "a write");
            }
            check(w.close().has_value(), "the writer's close");
        }
        slice<const byte> file = out.data();
        sgcl_fuzz::output(file.size());   // the file the writer produced
        {
            auto back = crypto::age::decrypt(file, the_identity());
            sgcl_fuzz::output(back ? back->size() : 0);
            check(back && back->size() == plain.size() && std::memcmp(back->data(), plain.data(), plain.size()) == 0, "the writer's file in one shot");
        }
        const size_t read_piece = 1 + piece * 37 % MostPiece;
        {
            const Streamed sync = read_stream(file, read_piece, false);
            check(sync.ok && sync.out == plain, "the writer's file through read");
            same(sync, read_stream(file, read_piece, true), "the writer's file through async_read");
        }
        // a bit flipped in the last two chunks (a boundary's tag, a chunk's
        // middle, the last chunk): refused, by both read forms alike
        vector<byte> damaged(file.begin(), file.end());
        const size_t tail = std::min(damaged.size(), 2 * (chunk + 16));
        const size_t at = damaged.size() - 1 - (size_t(size ? p[0] : 0) * 65599 + size) % tail;
        damaged[at] ^= byte(1u << (size % 8));
        check(!crypto::age::decrypt(damaged, the_identity()).has_value(), "a flipped bit decrypted");
        const Streamed bad = read_stream(damaged, read_piece, false);
        check(!bad.ok, "a flipped bit read to the end");
        same(bad, read_stream(damaged, read_piece, true), "a flipped bit through async_read");
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    const span<const byte> data(reinterpret_cast<const byte*>(p), size);
    const uint8_t mode = size ? p[0] : 0;
    const size_t piece = size ? 1 + p[0] % 200 : 1;
    // the input as a file
    auto one = crypto::age::decrypt(data, the_identity());
    sgcl_fuzz::output(one ? one->size() : 0);
    // the stream reads a slice of a buffer of exactly the input's size
    // (DESIGN 826, 832)
    const sgcl_fuzz::exact exact(p, size);
    const Streamed streamed = read_stream(exact.bytes(), piece, false);
    if (one && !crypto::detail::age::is_armored(reinterpret_cast<const unsigned char*>(p), size)) {
        check(streamed.ok && streamed.out == std::string(reinterpret_cast<const char*>(one->data()), one->size()), "the stream and the one-shot differ");
    }
    if (mode & 2) {
        same(streamed, read_stream(exact.bytes(), piece, true), "read and async_read differ");
    }
    if (mode & 4) {
        read_then_close(exact.bytes(), piece);
    }
    (void)crypto::age::decrypt_with_passphrase(data, crypto::secret_text("pw").as_span(), 4);
    (void)crypto::age::detail::Unwrapper::recipient_from(std::string_view(reinterpret_cast<const char*>(p), size));
    (void)crypto::age::identity::parse(data);
    // the input as a plaintext
    const bool armor = mode & 1;
    auto file = crypto::age::encrypt(data, the_identity().to_recipient(), {.armor = armor});
    auto back = crypto::age::decrypt(file, the_identity());
    sgcl_fuzz::output(file.size() + (back ? back->size() : 0));
    check(back && back->size() == size && (size == 0 || std::memcmp(back->data(), p, size) == 0), "a round trip");
    if (!armor) {
        const Streamed s = read_stream(file, std::min(piece * 37, MostPiece), false);
        check(s.ok && s.out == std::string(reinterpret_cast<const char*>(p), size), "a round trip through the reader");
        const size_t bit = (size_t(size ? p[size - 1] : 0) * 131 + size) % (file.size() * 8);
        file[bit / 8] ^= byte(1u << (bit % 8));
        check(!crypto::age::decrypt(file, the_identity()).has_value(), "a flipped bit decrypted");
    }
    if (mode & 8) {
        across_chunks(p, size, piece);
    }
    return 0;
}
