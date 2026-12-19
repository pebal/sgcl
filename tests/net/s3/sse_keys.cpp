//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The keys of SSE at the server and in its store (DESIGN 779, RULES 3.17):
// an object's data key, an SSE-C key and the SSE-S3 master key are held
// only as crypto::secret<32>, so none of them is left behind in memory
// nobody zeroes once the call that used it returns —
//   - on the thread's stack below the caller, after the steps of a put and
//     a get of each kind (the SSE-C key decoded from its field, its MD5 and
//     HMAC, a data key drawn and wrapped; a data key unwrapped), searched by
//     tests/crypto/stack_search.h's method for every 8-byte run of a key;
//   - in a block the program's operator delete frees, on any thread, while
//     the same steps, a store's writer and reader and a whole put and get
//     through a client run (the free probe of tests/common/memory_meter);
//   - in the managed states of a blob's writer and an object's reader once
//     their work ended (the last block sealed, the last byte read).
// The tests read the keys' bytes through their address, so that the same
// source compiles on the code before DESIGN 779 (std::array<unsigned char,
// 32> keys), where the stack and state tests fail with the counts in their
// comments; the freed-block test passes there too and guards against a key
// coming back in freed plain memory.
#include <tests/net/s3/common.h>
#include <src/net/s3/server_state.h>
#include <src/net/s3/detail/store_state.h>
#include <tests/crypto/stack_search.h>
#include <tests/common/memory_meter_internal.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/encoding/base64.h>
#include <tests/common/text_bytes.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <thread>
#include <type_traits>
#include <utility>

using namespace s3_test;

namespace {
    namespace d = s3::detail;

    using Bytes32 = std::array<unsigned char, 32>;

    // The key type of the server and the store: crypto::secret<32> (std::array<unsigned char, 32> before DESIGN 779)
    using Key = std::remove_cvref_t<decltype(*std::declval<d::WriteSse&>().data_key)>;
    static_assert(sizeof(Key) == 32, "a key's 32 bytes at its address");

    // 32 bytes of a key, none of them zero, different for each seed
    Bytes32 pattern(unsigned seed) {
        Bytes32 b;
        for (unsigned i = 0; i < 32; ++i) {
            b[i] = static_cast<unsigned char>((seed * 31 + 7 * i + 1) % 255 + 1);
        }
        return b;
    }

    // (a template, so that the branch of the other key type is discarded)
    template<class K = Key>
    K make_key(const Bytes32& b) {
        if constexpr (std::is_same_v<K, Bytes32>) {
            return b;
        } else {
            auto k = crypto::detail::SecretAccess::make<32>();
            std::memcpy(crypto::detail::SecretAccess::data(k), b.data(), 32);
            return k;
        }
    }

    // A key's bytes, read where they lie (the key types keep them at their address)
    template<class K>
    Bytes32 key_bytes(const K& k) {
        static_assert(sizeof(K) == 32);
        Bytes32 b;
        std::memcpy(b.data(), static_cast<const void*>(&k), 32);
        return b;
    }

    template<class K>
    span<const byte> kek_of(const K& k) {
        return span<const byte>(reinterpret_cast<const byte*>(static_cast<const void*>(&k)), 32);
    }

    // A field of a state that holds a key (optional<secret<32>>, a std::array before) set to b
    template<class F>
    void set_key(F& field, const Bytes32& b) {
        if constexpr (std::is_same_v<F, Bytes32>) {
            field = b;
        } else {
            field.emplace(make_key(b));
        }
    }

    // A server's state of its own: a memory store with a salt, the master key of SSE-S3 when one is given
    tracked_ptr<d::ServerState> server_state(const Bytes32* master) {
        tracked_ptr st = make_tracked<d::ServerState>();
        st->store = make_tracked<d::StoreState>();
        Bytes32 salt = pattern(90);
        std::memcpy(st->store->salt.data(), salt.data(), 32);
        if (master) {
            st->master.key = crypto::detail::SecretAccess::make<32>();
            st->master.given = true;
            std::memcpy(crypto::detail::SecretAccess::data(*st->master.key), master->data(), 32);
        }
        return st;
    }

    // A request with the SSE-C fields of the key c
    http::request customer_request(const char* method, const Bytes32& c) {
        http::request r(method, "http://127.0.0.1/bkt/k");
        span<const byte> key(reinterpret_cast<const byte*>(c.data()), 32);
        auto md5 = crypto::md5::of(key);
        r.set_header("x-amz-server-side-encryption-customer-algorithm", "AES256");
        r.set_header("x-amz-server-side-encryption-customer-key", encoding::base64::standard.encode(key));
        r.set_header("x-amz-server-side-encryption-customer-key-MD5", encoding::base64::standard.encode(span<const byte>(md5.data(), md5.size())));
        return r;
    }

    // The 8-byte runs of keys, at every offset of each: what a copy of a key leaves in an aligned word wherever
    // the copy lay
    struct Runs {
        uint64_t value[4 * 25];
        size_t count = 0;

        void add(const Bytes32& k) {
            for (size_t at = 0; at + 8 <= 32; ++at) {
                std::memcpy(&value[count++], k.data() + at, 8);
            }
        }

        bool has(uint64_t w) const noexcept {
            for (size_t i = 0; i < count; ++i) {
                if (value[i] == w) {
                    return true;
                }
            }
            return false;
        }
    };

    // How many of a block's 8-byte windows (every offset) are a run of the keys
    size_t runs_in(const unsigned char* p, size_t n, const Runs& runs) noexcept {
        size_t found = 0;
        for (size_t at = 0; at + 8 <= n; ++at) {
            uint64_t w;
            std::memcpy(&w, p + at, 8);
            found += runs.has(w) ? 1 : 0;
        }
        return found;
    }

#if defined(SGCL_TEST_STACK_WORDS)
    // stack_search::found_below over the runs: the aligned words of the stack below the caller that are a run of
    // a key. Kept to a fixed table, so that the runs of a key known only after the call (a data key drawn by it)
    // are counted with no call that allocates between the call and the search
    SGCL_NOINLINE size_t runs_below(const Runs& runs) {
        alignas(16) unsigned char below[stack_search::searched];
        __asm__ __volatile__("" : : "r"(below) : "memory");   // as written by someone else: what the calls left
        size_t found = 0;
        for (size_t at = 0; at + 8 <= sizeof below; at += 8) {
            uint64_t w;
            std::memcpy(&w, below + at, 8);
            if (w != 0 && runs.has(w)) {
                ++found;
            }
        }
        return found;
    }
#endif

    // The blocks the program's operator delete frees while armed, on every thread, that hold a run of the keys
    // (the probe runs inside operator delete: static storage, nothing allocated, no lock). A store of armed and a
    // load of inside on one side, the other way round on the probe's (seq_cst both): after stop() no probe reads
    // the runs (RULES 14, pitfall 23)
    struct FreedRuns {
        std::atomic<bool> armed{false};
        std::atomic<size_t> inside{0};
        std::atomic<size_t> blocks{0};
        Runs runs;
    };

    FreedRuns freed_runs;

    void record_runs(const void* p, size_t n) noexcept {
        FreedRuns& f = freed_runs;
        f.inside.fetch_add(1, std::memory_order_seq_cst);
        if (f.armed.load(std::memory_order_seq_cst) && runs_in(static_cast<const unsigned char*>(p), n, f.runs) != 0) {
            f.blocks.fetch_add(1, std::memory_order_relaxed);
        }
        f.inside.fetch_sub(1, std::memory_order_seq_cst);
    }

    struct FreedRunsWatch {
        explicit FreedRunsWatch(const Runs& runs) {
            freed_runs.runs = runs;
            freed_runs.blocks.store(0);
            memory_meter_detail::free_probe().store(record_runs, std::memory_order_release);
            freed_runs.armed.store(true, std::memory_order_seq_cst);
        }

        FreedRunsWatch(const FreedRunsWatch&) = delete;
        FreedRunsWatch& operator=(const FreedRunsWatch&) = delete;

        ~FreedRunsWatch() {
            stop();
            memory_meter_detail::free_probe().store(nullptr, std::memory_order_release);
        }

        void stop() noexcept {
            freed_runs.armed.store(false, std::memory_order_seq_cst);
            while (freed_runs.inside.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
        }

        static size_t blocks() noexcept {
            return freed_runs.blocks.load();
        }
    };

    // Whether the probe sees the blocks of this program's operator delete (not under a sanitizer, nor on Windows)
    bool probe_sees_frees() {
        Runs r;
        Bytes32 canary = pattern(77);
        r.add(canary);
        FreedRunsWatch w(r);
        void* block = ::operator new(64);
        auto* volatile p = static_cast<volatile unsigned char*>(block);
        for (size_t i = 0; i < 32; ++i) {
            p[i] = canary[i];
        }
        ::operator delete(block);
        w.stop();
        return FreedRunsWatch::blocks() == 1;
    }

    // A version of "bkt"/"k" sealed with the data key dk: wrapped under kek (kind 1: the master key, 2: an SSE-C
    // key, whose HMAC it keeps)
    d::Version sealed_version(const d::ServerState& st, uint8_t kind, const Key& kek, const Key& dk) {
        d::Version v;
        v.key = "k";
        v.sse.kind = kind;
        v.sse.wrapped = d::wrap_key(kek_of(kek), dk, "bkt/k");
        if (kind == 2) {
            v.sse.key_hmac = d::customer_hmac(*st.store, kek);
        }
        return v;
    }
}

#if defined(SGCL_TEST_STACK_WORDS)
// The steps of a put and a get with SSE-C, called below the test's frame:
// the key decoded from its field and checked against its MD5, a data key
// wrapped under it and its HMAC made (the put's), then the version's data key
// unwrapped under it after the HMAC's check (the get's). No 8-byte run of the
// SSE-C key or the data key stays on the stack below. On fa47fedc1: the
// failure message's counts (the key copied out of its decoding into a plain
// array, the unwrapped key's array, MD5's message words)
TEST(S3SseKeys, ACustomerKeysPutAndGetLeaveNoKeyOnTheStack) {
    const Bytes32 c = pattern(1), dk = pattern(2);
    tracked_ptr st = server_state(nullptr);
    http::request put = customer_request("PUT", c);
    http::request get = customer_request("GET", c);
    const Key dkey = make_key(dk);
    Runs runs;
    runs.add(c);
    runs.add(dk);
    optional<Key> ck;
    std::string wrapped, hmac;
    stack_search::clear_below();
    stack_search::call_below([&] {
        auto k = d::customer_key(put);
        if (k && *k) {
            wrapped = d::wrap_key(kek_of(**k), dkey, "bkt/k");
            hmac = d::customer_hmac(*st->store, **k);
            ck.emplace(std::move(**k));
        }
    });
    const size_t put_left = runs_below(runs);
    ASSERT_TRUE(ck);
    EXPECT_TRUE(key_bytes(*ck) == c);
    d::Version v;
    v.key = "k";
    v.sse.kind = 2;
    v.sse.wrapped = wrapped;
    v.sse.key_hmac = hmac;
    optional<Key> got;
    stack_search::clear_below();
    stack_search::call_below([&] {
        auto k = d::read_key(*st, get, "bkt", v);
        if (k && *k) {
            got.emplace(std::move(**k));
        }
    });
    const size_t get_left = runs_below(runs);
    ASSERT_TRUE(got);
    EXPECT_TRUE(key_bytes(*got) == dk);
    EXPECT_EQ(put_left, 0u) << "words of the SSE-C key or the data key on the stack after the put's steps";
    EXPECT_EQ(get_left, 0u) << "words of the SSE-C key or the data key on the stack after the get's steps";
}

// The same for SSE-S3: write_sse of a request that asks for it draws a data
// key and wraps it under the master key; read_key unwraps it again. No run of
// the master key or of the data key (known once write_sse returned it) on the
// stack below. On fa47fedc1: the counts of the failure message (the drawn
// key's array, the unwrapped key's array and open's copy)
TEST(S3SseKeys, AnSseS3PutAndGetLeaveNoKeyOnTheStack) {
    const Bytes32 m = pattern(3);
    tracked_ptr st = server_state(&m);
    http::request put("PUT", "http://127.0.0.1/bkt/k");
    put.set_header("x-amz-server-side-encryption", "AES256");
    http::request get("GET", "http://127.0.0.1/bkt/k");
    optional<d::WriteSse> w;
    stack_search::clear_below();
    stack_search::call_below([&] {
        auto r = d::write_sse(*st, put, "bkt", "k");
        if (r) {
            w.emplace(std::move(*r));
        }
    });
    // the runs of the data key drawn in the call, made with no call between it and the search
    Runs runs;
    runs.add(m);
    Bytes32 dk{};
    if (w && w->data_key) {
        std::memcpy(dk.data(), static_cast<const void*>(&*w->data_key), 32);
    }
    runs.add(dk);
    const size_t put_left = runs_below(runs);
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->data_key);
    EXPECT_EQ(w->info.kind, 1);
    d::Version v;
    v.key = "k";
    v.sse = w->info;
    optional<Key> got;
    stack_search::clear_below();
    stack_search::call_below([&] {
        auto k = d::read_key(*st, get, "bkt", v);
        if (k && *k) {
            got.emplace(std::move(**k));
        }
    });
    const size_t get_left = runs_below(runs);
    ASSERT_TRUE(got);
    EXPECT_TRUE(key_bytes(*got) == dk);
    EXPECT_EQ(put_left, 0u) << "words of the master key or the data key on the stack after write_sse";
    EXPECT_EQ(get_left, 0u) << "words of the master key or the data key on the stack after read_key";
}
#endif

// No block the program's operator delete frees, on any thread, holds a run
// of the keys while the key steps of both kinds run, a store's writer seals
// and its reader opens an object under a data key, and a whole put and get
// go through a client and the server (SSE-C over TLS, SSE-S3): what the
// program frees itself is the plain memory nobody zeroes. Passes on
// fa47fedc1 too (0 blocks): the old copies lay on the stack and in managed
// memory, which the probe does not see; a guard against a copy in freed plain
// memory coming back
TEST(S3SseKeys, NoFreedBlockHoldsAKey) {
    if (!probe_sees_frees()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const Bytes32 c = pattern(4), dk = pattern(5), m = pattern(6);
    tracked_ptr st = server_state(&m);
    const Key dkey = make_key(dk), mkey = make_key(m);
    std::string data = bytes_of(150000, 7);   // three blocks of 64 KB
    Fixture f;
    f.tls = true;
    crypto::secret_bytes master(32);
    std::memcpy(master.as_span().data(), m.data(), 32);
    f.so.master_key = std::move(master);
    f.start();
    auto client = f.client();
    ASSERT_TRUE(client.create_bucket("bkt"));
    crypto::secret_bytes kb(32);
    std::memcpy(kb.as_span().data(), c.data(), 32);
    s3::sse_customer_key customer(kb);
    Runs runs;
    runs.add(c);
    runs.add(dk);
    runs.add(m);
    size_t freed = 0;
    {
        FreedRunsWatch watch(runs);
        // the key steps: SSE-C's put and get, SSE-S3's
        http::request put = customer_request("PUT", c);
        auto k = d::customer_key(put);
        ASSERT_TRUE(k && *k);
        d::Version vc = sealed_version(*st, 2, **k, dkey);
        auto kc = d::read_key(*st, customer_request("GET", c), "bkt", vc);
        ASSERT_TRUE(kc && *kc);
        d::Version vs = sealed_version(*st, 1, mkey, dkey);
        auto ks = d::read_key(*st, http::request("GET", "http://127.0.0.1/bkt/k"), "bkt", vs);
        ASSERT_TRUE(ks && *ks);
        EXPECT_TRUE(key_bytes(**ks) == dk);
        // a store's writer and reader under the data key
        optional<Key> wk;
        wk.emplace(make_key(dk));
        auto bw = d::blob_begin(st->store, std::string(), std::move(wk)).wait();
        ASSERT_TRUE(bw);
        ASSERT_TRUE(d::blob_write(*bw, kept_bytes(as_bytes(data))).wait());
        auto seg = d::blob_finish(*bw).wait();
        ASSERT_TRUE(seg);
        d::Version vb;
        vb.segments.push_back(*seg);
        vb.size = data.size();
        optional<Key> rk;
        rk.emplace(make_key(dk));
        io::reader in = d::object_reader(st->store, vb, std::move(rk), 0, data.size());
        auto back = in.read_all();
        ASSERT_TRUE(back);
        EXPECT_TRUE(str(*back) == data);
        // a whole put and get of each kind through the client
        ASSERT_TRUE(client.put("bkt", "c.bin", as_bytes(data), {.sse_customer = s3::sse_customer_key(customer)}));
        auto gc = client.get("bkt", "c.bin", {.sse_customer = s3::sse_customer_key(customer)});
        ASSERT_TRUE(gc);
        EXPECT_TRUE(str(*gc->bytes()) == data);
        ASSERT_TRUE(client.put("bkt", "s.bin", as_bytes(data), {.server_side = s3::sse::s3}));
        auto gs = client.get("bkt", "s.bin");
        ASSERT_TRUE(gs);
        EXPECT_TRUE(str(*gs->bytes()) == data);
        watch.stop();
        freed = FreedRunsWatch::blocks();
    }
    EXPECT_EQ(freed, 0u) << "blocks freed with a run of a key in them";
}

// The managed states that hold a data key zero it when their work ends
// (RULES 3.17), not in the sweep that finds them dead later: a blob's writer
// once its last block is sealed (blob_finish) or it is abandoned, an
// object's reader once its last byte is read. The states' bytes, read while
// a tracked_ptr still holds them, keep no run of the key. On fa47fedc1: the
// counts of the failure messages (the key's array in each state)
TEST(S3SseKeys, TheWriterAndTheReaderZeroTheirKeyWhenTheirWorkEnds) {
    const Bytes32 dk = pattern(8);
    Runs runs;
    runs.add(dk);
    tracked_ptr store = make_tracked<d::StoreState>();
    std::string data = bytes_of(70000, 9);   // two blocks, the second short
    optional<Key> wk;
    wk.emplace(make_key(dk));
    auto bw = d::blob_begin(store, std::string(), std::move(wk)).wait();
    ASSERT_TRUE(bw);
    ASSERT_TRUE(d::blob_write(*bw, kept_bytes(as_bytes(data))).wait());
    auto seg = d::blob_finish(*bw).wait();
    ASSERT_TRUE(seg);
    const size_t in_writer = runs_in(reinterpret_cast<const unsigned char*>(&**bw), sizeof(d::BlobWriterState), runs);
    // abandoned half-way: the same
    optional<Key> ak;
    ak.emplace(make_key(dk));
    auto aw = d::blob_begin(store, std::string(), std::move(ak)).wait();
    ASSERT_TRUE(aw);
    ASSERT_TRUE(d::blob_write(*aw, kept_bytes(as_bytes(data))).wait());
    d::blob_abandon(**aw);
    const size_t in_abandoned = runs_in(reinterpret_cast<const unsigned char*>(&**aw), sizeof(d::BlobWriterState), runs);
    // the reader of the whole object, read to its end through the reader's own steps
    tracked_ptr r = make_tracked<d::ObjectReaderState>();
    r->store = store;
    r->segments.push_back(*seg);
    r->encrypted = true;
    set_key(r->key, dk);
    r->pos = 0;
    r->end = data.size();
    std::string back;
    sgcl::vector<byte> buf(10000);   // an asynchronous read keeps its buffer: owned (DESIGN 682)
    for (;;) {
        auto n = d::object_read(r, buf.as_slice()).wait();
        ASSERT_TRUE(n);
        if (*n == 0) {
            break;
        }
        back.append(reinterpret_cast<const char*>(buf.data()), *n);
    }
    EXPECT_TRUE(back == data);
    const size_t in_reader = runs_in(reinterpret_cast<const unsigned char*>(&*r), sizeof(d::ObjectReaderState), runs);
    EXPECT_EQ(in_writer, 0u) << "runs of the data key in the writer's state after blob_finish";
    EXPECT_EQ(in_abandoned, 0u) << "runs of the data key in the writer's state after blob_abandon";
    EXPECT_EQ(in_reader, 0u) << "runs of the data key in the reader's state after its last byte";
}

// Module review D5: the plaintext of an SSE block in progress (the writer's
// pending, up to 64 KB) was cleared without zeroing when the block was
// sealed, and left as it was when the blob was abandoned; its comment said
// "zeroed when sealed". Now every byte of the room the writer wrote is zero
// after a seal and after an abandon (the room is kept, reserved once: it is
// read here as far as the writer filled it, the rest of the block being
// whatever the allocator gave, which the writer never wrote)
TEST(S3SseKeys, TheBlockInProgressIsZeroedWhenSealedAndWhenAbandoned) {
    tracked_ptr store = make_tracked<d::StoreState>();
    std::string data(70000, 'P');   // a full block sealed when the 70 000th byte comes, the rest pending
    auto zero_room = [](const std::string& s, size_t written) {
        const char* p = s.data();
        for (size_t i = 0; i < written && i < s.capacity(); ++i) {
            if (p[i] == 'P') {
                return false;
            }
        }
        return true;
    };
    optional<Key> wk;
    wk.emplace(make_key(pattern(10)));
    auto bw = d::blob_begin(store, std::string(), std::move(wk)).wait();
    ASSERT_TRUE(bw);
    ASSERT_TRUE(d::blob_write(*bw, kept_bytes(as_bytes(data.substr(0, 65536)))).wait());
    ASSERT_TRUE(d::blob_write(*bw, kept_bytes(as_bytes(data.substr(65536)))).wait());   // the first block sealed
    EXPECT_EQ((*bw)->pending.size(), 70000u - 65536u);
    ASSERT_TRUE(d::blob_finish(*bw).wait());
    EXPECT_TRUE((*bw)->pending.empty());
    EXPECT_TRUE(zero_room((*bw)->pending, 65536)) << "the sealed blocks' plaintext left in the writer's room";
    optional<Key> ak;
    ak.emplace(make_key(pattern(11)));
    auto aw = d::blob_begin(store, std::string(), std::move(ak)).wait();
    ASSERT_TRUE(aw);
    ASSERT_TRUE(d::blob_write(*aw, kept_bytes(as_bytes(data.substr(0, 1000)))).wait());
    d::blob_abandon(**aw);
    EXPECT_TRUE(zero_room((*aw)->pending, 1000)) << "an abandoned block's plaintext left in the writer's room";
}

namespace {
    // What the test hook sees of the writer's state a failed blob_begin drops: the runs of the key in it
    Runs failed_begin_key;
    std::atomic<size_t> failed_begins{0};
    std::atomic<size_t> runs_in_failed_begin{0};

    void on_failed_begin(const d::BlobWriterState& w) noexcept {
        failed_begins.fetch_add(1);
        runs_in_failed_begin.fetch_add(runs_in(reinterpret_cast<const unsigned char*>(&w), sizeof w, failed_begin_key));
    }
}

// A blob_begin that fails (here its mkdir: the store's root is a regular
// file) ends the writer's work at once (RULES 3.17, "an error"): the state it
// drops, which nobody can abandon, never took the key, so nothing keeps the
// key until the sweep. On fa47fedc1 with the hook added: 25 runs in the
// dropped state (the key moved in before the mkdir)
TEST(S3SseKeys, AFailedBlobBeginDropsNoStateHoldingTheKey) {
    const Bytes32 dk = pattern(12);
    failed_begin_key = Runs();
    failed_begin_key.add(dk);
    failed_begins = 0;
    runs_in_failed_begin = 0;
    auto dir = temp_dir("sse-begin");
    auto root = dir / "a-file";
    {
        FILE* file = std::fopen(root.string().c_str(), "w");
        ASSERT_TRUE(file != nullptr);
        std::fclose(file);
    }
    tracked_ptr store = make_tracked<d::StoreState>();
    store->memory = false;
    store->root = root.string();
    optional<Key> k;
    k.emplace(make_key(dk));
    d::blob_begin_failed_test_hook.store(&on_failed_begin);
    auto bw = d::blob_begin(store, std::string("bkt"), std::move(k)).wait();
    d::blob_begin_failed_test_hook.store(nullptr);
    std::filesystem::remove_all(dir);
    EXPECT_FALSE(bw) << "a mkdir under a regular file succeeded";
    EXPECT_EQ(failed_begins.load(), 1u) << "the hook did not see the failure";
    EXPECT_EQ(runs_in_failed_begin.load(), 0u) << "runs of the data key in the state a failed blob_begin dropped";
}

// A read that fails half-way ends the reader's work (RULES 3.17, "an
// error"): a blob of two blocks whose second block is damaged gives its
// first block, then fails with EBADMSG; the reader's state keeps no run of
// the key after the failure, and the next read answers "a reader that
// failed" instead of trying again. A reader of an empty range takes no key.
// On fa47fedc1: 25 runs in the state after the failure (the key's array),
// and the next read fails on the block again
TEST(S3SseKeys, AReadThatFailsZeroesTheReadersKey) {
    const Bytes32 dk = pattern(10);
    Runs runs;
    runs.add(dk);
    tracked_ptr store = make_tracked<d::StoreState>();
    std::string data = bytes_of(70000, 11);   // two blocks, the second short
    optional<Key> wk;
    wk.emplace(make_key(dk));
    auto bw = d::blob_begin(store, std::string(), std::move(wk)).wait();
    ASSERT_TRUE(bw);
    ASSERT_TRUE(d::blob_write(*bw, kept_bytes(as_bytes(data))).wait());
    auto seg = d::blob_finish(*bw).wait();
    ASSERT_TRUE(seg);
    // one byte of the second block's ciphertext flipped
    auto blob = store->blobs.find(seg->blob);
    ASSERT_TRUE(blob != store->blobs.end());
    ASSERT_GT(blob->second->size(), d::SseBlock + d::SseTag + 10);
    (*blob->second)[d::SseBlock + d::SseTag + 10] ^= 0x01;
    tracked_ptr r = make_tracked<d::ObjectReaderState>();
    r->store = store;
    r->segments.push_back(*seg);
    r->encrypted = true;
    set_key(r->key, dk);
    r->pos = 0;
    r->end = data.size();
    sgcl::vector<byte> buf(10000);   // an asynchronous read keeps its buffer: owned (DESIGN 682)
    size_t given = 0;
    optional<io::error> failed;
    for (;;) {
        auto n = d::object_read(r, buf.as_slice()).wait();
        if (!n) {
            failed = n.error();
            break;
        }
        ASSERT_NE(*n, 0u) << "the reader ended without the failure";
        given += *n;
    }
    ASSERT_TRUE(failed.has_value());
    EXPECT_EQ(given, d::SseBlock) << "the first block given whole";
    EXPECT_EQ(failed->code(), error_code(EBADMSG, std::system_category()));
    EXPECT_EQ(str(failed->path()), "a block that does not decrypt");
    const size_t in_failed = runs_in(reinterpret_cast<const unsigned char*>(&*r), sizeof(d::ObjectReaderState), runs);
    EXPECT_EQ(in_failed, 0u) << "runs of the data key in the reader's state after a failed read";
    auto again = d::object_read(r, buf.as_slice()).wait();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), error_code(EBADMSG, std::system_category()));
    EXPECT_EQ(str(again.error().path()), "a reader that failed");
    // a reader of an empty range (first == last + 1): its state is reached through the reader's object, the
    // ObjectReader whose one member is the tracked_ptr of the state (io::reader: owner, object, table)
    d::Version v;
    v.segments.push_back(*seg);
    v.size = data.size();
    optional<Key> ek;
    ek.emplace(make_key(dk));
    io::reader empty = d::object_reader(store, v, std::move(ek), 5, 5);
    static_assert(sizeof(io::reader) == 3 * sizeof(void*) && std::is_standard_layout_v<d::ObjectReader>);
    void* object = nullptr;
    std::memcpy(&object, reinterpret_cast<const unsigned char*>(&empty) + sizeof(void*), sizeof object);
    const auto& es = *static_cast<const tracked_ptr<d::ObjectReaderState>*>(object);
    ASSERT_EQ(es->pos, 5u);
    ASSERT_EQ(es->end, 5u);
    const size_t in_empty = runs_in(reinterpret_cast<const unsigned char*>(&*es), sizeof(d::ObjectReaderState), runs);
    EXPECT_EQ(in_empty, 0u) << "runs of the data key in the state of a reader of an empty range";
}
