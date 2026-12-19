//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The freed-block watch (freed_watch.h) and the operator new and delete of
// the crypto test programs that keep it: a unit of its own (DESIGN 1105), so
// that every program whose tests call the watch compiles it: tests_crypto and
// tests_crypto_portable (the module's sources), and the shared build's
// tests_crypto_white_box (sgcl_white_box_sources' HELPERS, tests/CMakeLists.txt),
// whose moved openpgp_gpg.cpp and secret_surface.cpp call it. Moved from
// secret_bytes.cpp, unchanged but for the count of operator new, which
// secret_bytes.cpp's tests read through begin_new_count/end_new_count, and
// the quarantine of package 1271 (secret_surface.cpp's tests), which keeps
// the blocks freed on every thread and searches them at its end for the
// secrets and their encoded forms. The size of a block allocated before the
// quarantine began is malloc_size's on macOS, malloc_usable_size's on Linux
// and _msize's on Windows (the last two UNTESTED here).
#include <tests/crypto/freed_watch.h>
#include <tests/common/own_new_probe_hooks.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <new>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

namespace {
    thread_local size_t news = 0;
    thread_local bool counting = false;

    // A text watched for in the blocks freed on this thread while a test
    // asks (watched_text non-empty): the blocks allocated meanwhile are
    // remembered with their sizes, and a freed one that still holds the
    // text counts in freed_with_text. What a secret left behind in a
    // std::string's buffer looks like
    thread_local const char* watched_text = nullptr;
    thread_local size_t watched_size = 0;
    thread_local size_t watched_piece = 0;   // 0: the whole text
    thread_local size_t freed_with_text = 0;
    thread_local size_t freed_watched = 0;
    struct Block {
        void* p;
        size_t n;
    };
    thread_local Block watched_blocks[1024];
    thread_local size_t watched_count = 0;

    void watch_allocated(void* p, size_t n) noexcept {
        if (watched_text != nullptr && watched_count < 1024) {
            watched_blocks[watched_count++] = {p, n};
        }
    }

    void watch_freed(void* p) noexcept {
        if (watched_text == nullptr || p == nullptr) {
            return;
        }
        for (size_t i = 0; i < watched_count; ++i) {
            if (watched_blocks[i].p == p) {
                ++freed_watched;
                const char* b = static_cast<const char*>(p);
                const size_t n = watched_blocks[i].n;
                const size_t piece = watched_piece ? watched_piece : watched_size;
                bool found = false;
                for (size_t at = 0; !found && at + piece <= n; ++at) {
                    for (size_t from = 0; from + piece <= watched_size; ++from) {
                        if (std::memcmp(b + at, watched_text + from, piece) == 0) {
                            found = true;
                            break;
                        }
                    }
                }
                freed_with_text += found ? 1 : 0;
                watched_blocks[i] = watched_blocks[--watched_count];
                return;
            }
        }
    }
}

namespace {
    // The watch over every thread's blocks (begin_freed_watch_all_threads):
    // a table under a spin lock, the blocks allocated while it is on; a free
    // looks its block up, searches it for the text and drops it
    std::atomic<bool> all_on{false};
    std::atomic_flag all_lock = ATOMIC_FLAG_INIT;
    const char* all_text = nullptr;
    size_t all_size = 0;
    size_t all_freed_with_text = 0;
    constexpr size_t AllBlocks = 65536;
    Block all_blocks[AllBlocks];
    size_t all_count = 0;

    struct AllLock {
        AllLock() noexcept {
            while (all_lock.test_and_set(std::memory_order_acquire)) {
            }
        }

        ~AllLock() {
            all_lock.clear(std::memory_order_release);
        }
    };

    void watch_all_allocated(void* p, size_t n) noexcept {
        if (!all_on.load(std::memory_order_relaxed)) {
            return;
        }
        AllLock g;
        if (all_text != nullptr && all_count < AllBlocks) {
            all_blocks[all_count++] = {p, n};
        }
    }

    void watch_all_freed(void* p) noexcept {
        if (!all_on.load(std::memory_order_relaxed) || p == nullptr) {
            return;
        }
        AllLock g;
        for (size_t i = all_count; i-- > 0;) {
            if (all_blocks[i].p == p) {
                const char* b = static_cast<const char*>(p);
                const size_t n = all_blocks[i].n;
                for (size_t at = 0; at + all_size <= n; ++at) {
                    if (std::memcmp(b + at, all_text, all_size) == 0) {
                        ++all_freed_with_text;
                        break;
                    }
                }
                all_blocks[i] = all_blocks[--all_count];
                return;
            }
        }
    }
}

namespace crypto_test {
    void begin_freed_watch_all_threads(const char* text, size_t n) noexcept {
        AllLock g;
        all_count = 0;
        all_freed_with_text = 0;
        all_size = n;
        all_text = text;
        all_on.store(true, std::memory_order_relaxed);
    }

    size_t end_freed_watch_all_threads() noexcept {
        AllLock g;
        all_on.store(false, std::memory_order_relaxed);
        all_text = nullptr;
        all_count = 0;
        return all_freed_with_text;
    }

    void begin_freed_watch(const char* text, size_t n) noexcept {
        begin_freed_watch(text, n, 0);
    }

    void begin_freed_watch(const char* text, size_t n, size_t piece) noexcept {
        watched_count = 0;
        freed_with_text = 0;
        freed_watched = 0;
        watched_size = n;
        watched_piece = piece < n ? piece : 0;
        watched_text = text;
    }

    size_t freed_watch_blocks() noexcept {
        return freed_watched;
    }

    size_t freed_watch_count() noexcept {
        return freed_with_text;
    }

    size_t end_freed_watch() noexcept {
        watched_text = nullptr;
        watched_count = 0;
        return freed_with_text;
    }
}

namespace {
    // The quarantine (freed_watch.h): the blocks freed while it is on are
    // kept in q_kept, not given back; the sizes of the blocks allocated
    // while it is on in q_sizes, open addressing by address (an address is
    // never given twice meanwhile: its block, once freed, is kept)
    std::atomic<bool> q_on{false};
    std::atomic_flag q_lock = ATOMIC_FLAG_INIT;
    constexpr size_t QuarantineBlocks = 65536;
    Block q_kept[QuarantineBlocks];
    size_t q_kept_count = 0;
    size_t q_missed = 0;
    constexpr size_t QuarantineSizes = size_t(1) << 18;
    Block q_sizes[QuarantineSizes];
    size_t q_sizes_count = 0;

    struct QLock {
        QLock() noexcept {
            while (q_lock.test_and_set(std::memory_order_acquire)) {
            }
        }

        ~QLock() {
            q_lock.clear(std::memory_order_release);
        }
    };

    // The room of a block allocated before the quarantine began, whose size
    // nothing here recorded
    size_t block_size(void* p) noexcept {
#if defined(__APPLE__)
        return malloc_size(p);
#elif defined(_WIN32)
        return _msize(p);
#else
        return malloc_usable_size(p);
#endif
    }

    size_t q_slot(const void* p) noexcept {
        return size_t((reinterpret_cast<uintptr_t>(p) >> 4) * 0x9E3779B97F4A7C15ull) & (QuarantineSizes - 1);
    }

    void quarantine_allocated(void* p, size_t n) noexcept {
        if (!q_on.load(std::memory_order_relaxed)) {
            return;
        }
        QLock g;
        if (!q_on.load(std::memory_order_relaxed) || q_sizes_count >= QuarantineSizes / 4 * 3) {
            return;   // past three quarters full: the block's size is malloc_size's
        }
        for (size_t i = q_slot(p);; i = (i + 1) & (QuarantineSizes - 1)) {
            if (q_sizes[i].p == nullptr || q_sizes[i].p == p) {   // p again: a block given back unsearched (missed)
                q_sizes_count += q_sizes[i].p == nullptr ? 1 : 0;
                q_sizes[i] = {p, n};
                return;
            }
        }
    }

    size_t quarantine_size(void* p) noexcept {
        for (size_t i = q_slot(p);; i = (i + 1) & (QuarantineSizes - 1)) {
            if (q_sizes[i].p == p) {
                return q_sizes[i].n;
            }
            if (q_sizes[i].p == nullptr) {
                return block_size(p);   // allocated before begin
            }
        }
    }

    // Whether the block was kept (the caller then does not free it)
    bool quarantine_freed(void* p) noexcept {
        if (!q_on.load(std::memory_order_relaxed) || p == nullptr) {
            return false;
        }
        QLock g;
        if (!q_on.load(std::memory_order_relaxed)) {
            return false;
        }
        if (q_kept_count == QuarantineBlocks) {
            ++q_missed;
            return false;
        }
        q_kept[q_kept_count++] = {p, quarantine_size(p)};
        return true;
    }

    // The forms of the secrets (freed_watch.h), each searched by its pieces:
    // a piece of 8 bytes or more through a sorted index of its first 8
    // bytes, a shorter one (a secret under 8 bytes) by a plain search
    struct Form {
        const unsigned char* p;
        size_t n;
        size_t piece;
        const char* name;
        size_t secret;
    };
    constexpr size_t FormBytes = 4096;   // the secrets' bytes in all
    unsigned char forms_text[FormBytes * 32];
    size_t forms_used = 0;
    Form forms[256];
    size_t form_count = 0;
    struct Piece {
        uint64_t head;
        uint32_t form;
        uint32_t at;
    };
    Piece pieces[FormBytes * 32];
    size_t piece_count = 0;

    void add_form(const unsigned char* p, size_t n, size_t piece, const char* name, size_t secret) noexcept {
        if (n < 4 || form_count == std::size(forms)) {
            return;   // under 4 bytes of a form tells nothing
        }
        forms[form_count++] = {p, n, piece < n ? piece : n, name, secret};
    }

    unsigned char* form_room(size_t n) noexcept {
        if (forms_used + n > sizeof(forms_text)) {
            return nullptr;
        }
        unsigned char* r = forms_text + forms_used;
        forms_used += n;
        return r;
    }

    void add_hex(const unsigned char* s, size_t n, const char* digits, const char* name, size_t secret) noexcept {
        unsigned char* o = form_room(2 * n);
        if (o == nullptr) {
            return;
        }
        for (size_t i = 0; i < n; ++i) {
            o[2 * i] = static_cast<unsigned char>(digits[s[i] >> 4]);
            o[2 * i + 1] = static_cast<unsigned char>(digits[s[i] & 15]);
        }
        add_form(o, 2 * n, 24, name, secret);
    }

    // base64 or base32 of the secret as if `lead` bytes stood before it in
    // the encoded stream: only the characters every bit of which is the
    // secret's (RFC 4648 sections 4, 5 and 6 alphabets, no padding)
    void add_radix(const unsigned char* s, size_t n, size_t lead, size_t width, const char* alphabet, size_t piece,
                   const char* name, size_t secret) noexcept {
        const size_t bits = 8 * (lead + n);
        const size_t first = (8 * lead + width - 1) / width;   // the first character with none of the lead's bits
        const size_t last = bits / width;                      // past the last one with no bit past the end
        if (last <= first) {
            return;
        }
        unsigned char* o = form_room(last - first);
        if (o == nullptr) {
            return;
        }
        for (size_t c = first; c < last; ++c) {
            unsigned v = 0;
            for (size_t b = 0; b < width; ++b) {
                const size_t bit = width * c + b;
                const size_t byte = bit / 8;
                const unsigned x = byte < lead ? 0 : s[byte - lead];
                v = (v << 1) | ((x >> (7 - bit % 8)) & 1);
            }
            o[c - first] = static_cast<unsigned char>(alphabet[v]);
        }
        add_form(o, last - first, piece, name, secret);
    }

    void add_utf16(const unsigned char* s, size_t n, bool little, const char* name, size_t secret) noexcept {
        unsigned char* o = form_room(2 * n);
        if (o == nullptr) {
            return;
        }
        for (size_t i = 0; i < n; ++i) {
            o[2 * i + (little ? 0 : 1)] = s[i];
            o[2 * i + (little ? 1 : 0)] = 0;
        }
        add_form(o, 2 * n, 24, name, secret);
    }

    uint64_t head_of(const unsigned char* p) noexcept {
        uint64_t h;
        std::memcpy(&h, p, 8);
        return h;
    }

    void make_forms(const crypto_test::quarantine_secret* secrets, size_t count) noexcept {
        forms_used = 0;
        form_count = 0;
        piece_count = 0;
        static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        static const char b64url[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        static const char b32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
        size_t total = 0;
        for (size_t k = 0; k < count; ++k) {
            const auto* s = static_cast<const unsigned char*>(secrets[k].data);
            const size_t n = secrets[k].size;
            total += n;
            if (total > FormBytes) {
                break;   // past the room: the later secrets are not searched (freed_watch.h)
            }
            add_form(s, n, 12, "bytes", k);
            add_hex(s, n, "0123456789abcdef", "hex", k);
            add_hex(s, n, "0123456789ABCDEF", "HEX", k);
            for (size_t lead = 0; lead < 3; ++lead) {
                add_radix(s, n, lead, 6, b64, 16, "base64", k);
                add_radix(s, n, lead, 6, b64url, 16, "base64url", k);
            }
            for (size_t lead = 0; lead < 5; ++lead) {
                add_radix(s, n, lead, 5, b32, 19, "base32", k);
            }
            add_utf16(s, n, true, "utf16le", k);
            add_utf16(s, n, false, "utf16be", k);
        }
        for (size_t f = 0; f < form_count; ++f) {
            if (forms[f].piece < 8) {
                continue;
            }
            for (size_t at = 0; at + forms[f].piece <= forms[f].n && piece_count < std::size(pieces); ++at) {
                pieces[piece_count++] = {head_of(forms[f].p + at), uint32_t(f), uint32_t(at)};
            }
        }
        std::sort(pieces, pieces + piece_count, [](const Piece& a, const Piece& b) { return a.head < b.head; });
    }

    // The form found in the block, or nullptr
    const Form* search_block(const unsigned char* b, size_t n) noexcept {
        for (size_t at = 0; at + 8 <= n; ++at) {
            const uint64_t h = head_of(b + at);
            const Piece* lo = std::lower_bound(pieces, pieces + piece_count, h,
                                               [](const Piece& x, uint64_t v) { return x.head < v; });
            for (; lo != pieces + piece_count && lo->head == h; ++lo) {
                const Form& f = forms[lo->form];
                if (at + f.piece <= n && std::memcmp(b + at, f.p + lo->at, f.piece) == 0) {
                    return &f;
                }
            }
        }
        for (size_t i = 0; i < form_count; ++i) {
            const Form& f = forms[i];
            if (f.piece >= 8) {
                continue;
            }
            for (size_t at = 0; at + f.piece <= n; ++at) {
                for (size_t from = 0; from + f.piece <= f.n; ++from) {
                    if (std::memcmp(b + at, f.p + from, f.piece) == 0) {
                        return &f;
                    }
                }
            }
        }
        return nullptr;
    }
}

namespace crypto_test {
    void begin_quarantine() noexcept {
        QLock g;
        q_kept_count = 0;
        q_missed = 0;
        q_sizes_count = 0;
        std::memset(q_sizes, 0, sizeof(q_sizes));
        q_on.store(true, std::memory_order_relaxed);
    }

    quarantine_result end_quarantine(const quarantine_secret* secrets, size_t count) noexcept {
        {
            QLock g;   // a free of another thread in flight ends before the lock is taken
            q_on.store(false, std::memory_order_relaxed);
        }
        make_forms(secrets, count);
        quarantine_result r;
        r.blocks = q_kept_count;
        r.missed = q_missed;
        for (size_t i = 0; i < q_kept_count; ++i) {
            if (const Form* f = search_block(static_cast<const unsigned char*>(q_kept[i].p), q_kept[i].n)) {
                if (r.with_secret++ == 0) {
                    r.form = f->name;
                    r.secret = f->secret;
                }
            }
            std::free(q_kept[i].p);
        }
        q_kept_count = 0;
        return r;
    }
}

// operator new counted while a test asks, on its own thread
void* operator new(size_t n) {
    if (counting) {
        ++news;
    }
    if (void* p = std::malloc(n ? n : 1)) {
        watch_allocated(p, n);
        watch_all_allocated(p, n);
        quarantine_allocated(p, n);
        own_new_probe::on_new(p, n);   // the memory survey's counts (tests/common/own_new_probe.h)
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    watch_freed(p);
    watch_all_freed(p);
    own_new_probe::on_delete(p);
    if (!quarantine_freed(p)) {
        std::free(p);
    }
}

void operator delete(void* p, size_t) noexcept {
    watch_freed(p);
    watch_all_freed(p);
    own_new_probe::on_delete(p);
    if (!quarantine_freed(p)) {
        std::free(p);
    }
}

namespace crypto_test {
    void begin_new_count() noexcept {
        news = 0;
        counting = true;
    }

    size_t end_new_count() noexcept {
        counting = false;
        return news;
    }
}
