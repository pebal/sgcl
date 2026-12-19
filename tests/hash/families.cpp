//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// hash: the families hasher and consistent_hash under the model of DESIGN
// 734 (DESIGN 786, 787; MIXINS.md §9). Membership is nominal — the line and
// the contract — for the 39 hashers of hash and crypto and the two
// consistent hashes; a look-alike without the line, a liar with the line and
// without the contract, a SHAKE, KMAC (the provider without the family: no
// digest_size) and an AEAD are refused. Every operation of each family is
// called through the form a function over the family takes, on every member
// and on a minimal class of the test's own that gives only the contract; the
// provider's forms on a program's hasher that derives it, of() and of_file()
// a value where the class's value() gives a reference, and the provider's
// §6 shape. rendezvous and ring join the atomic protocol (req::handle).
//
// Expected values: the digests of "abc" from Python's hashlib and hmac
// (sha1 … sha3_512, blake2b/2s of each length, md5, hmac-sha256 with the key
// "key"), xxhsum 0.8 (xxh32, xxh64, xxh3_64, xxh3_128), openssl 3 (AES-CMAC:
// RFC 4493's key and 16-byte message, 070a16b4…), and the rows of
// tests/hash/hash_vectors.h (Go's hash packages and zlib) for the CRCs,
// Adler-32 and FNV over the random pattern of 19 bytes; the program's own
// hasher's by hand. For murmur3, siphash, maphash, crc of a model and blake3
// the family's form is held to the class's own one-shot, which their own
// suites check against their oracles.
#include <tests/hash/common.h>
#include <tests/hash/hash_vectors.h>
#include <tests/common/temp_dir.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/crypto/blake2.h>
#include <sgcl/crypto/blake3.h>
#include <sgcl/crypto/cmac.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha3.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/hash/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/io/stream.h>

#include <concepts>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

using namespace sgcl;
using hash_test::text;

namespace {
    // The program's hasher with the line and only the contract: no provider
    struct MinHasher {
        using families = sgcl::families<hash::family::hasher>;
        static constexpr size_t digest_size = 1;
        void update(span<const byte> data) noexcept {
            for (byte b : data) {
                s = uint8_t(s + uint8_t(b));
            }
        }
        uint8_t value() const noexcept { return s; }
        array<byte, 1> digest() const noexcept { return {byte(s)}; }
        void reset() noexcept { s = 0; }
        uint8_t s = 0;
    };

    // The program's hasher through the provider: its text forms, of(),
    // copy_from and of_file over the class's update(bytes) (DESIGN 786 §4.2)
    struct sum8 : hash::mixin::hasher<sum8> {
        using families = sgcl::families<hash::family::hasher>;
        static constexpr size_t digest_size = 1;
        using hasher::update;
        void update(span<const byte> data) noexcept {
            for (byte b : data) {
                s = uint8_t(s + uint8_t(b));
            }
        }
        uint8_t value() const noexcept { return s; }
        array<byte, 1> digest() const noexcept { return {byte(s)}; }
        void reset() noexcept { s = 0; }
        uint8_t s = 0;
    };

    // The program's hasher of the sketch's §4.2 shape whose value() gives
    // the result it keeps by reference: of() and of_file() hand out a copy
    // of it, as a deduced auto did on 34dc01081, never a reference into the
    // hasher they make and drop (review families-hash D1)
    struct RefHasher : hash::mixin::hasher<RefHasher> {
        using families = sgcl::families<hash::family::hasher>;
        static constexpr size_t digest_size = 1;
        using hasher::update;
        void update(span<const byte> data) noexcept {
            for (byte b : data) {
                sum[0] = byte(uint8_t(uint8_t(sum[0]) + uint8_t(b)));
            }
        }
        const array<byte, 1>& value() const noexcept { return sum; }
        array<byte, 1> digest() const noexcept { return sum; }
        void reset() noexcept { sum = {}; }
        array<byte, 1> sum = {};
    };

    // A member whose value() gives a reference to a C array it keeps: no
    // function returns an array by value, so there is no copy to give, and
    // of() and of_file() are refused at compile time rather than handing
    // out a pointer into the hasher they drop (std::decay_t made one on
    // 074a18c5d; re-review families-hash R1)
    struct CArrayHasher : hash::mixin::hasher<CArrayHasher> {
        using families = sgcl::families<hash::family::hasher>;
        static constexpr size_t digest_size = 1;
        using hasher::update;
        void update(span<const byte> data) noexcept {
            for (byte b : data) {
                sum[0] = byte(uint8_t(uint8_t(sum[0]) + uint8_t(b)));
            }
        }
        const byte (&value() const noexcept)[1] { return sum; }
        array<byte, 1> digest() const noexcept { return {sum[0]}; }
        void reset() noexcept { sum[0] = byte(0); }
        byte sum[1] = {};
    };

    // A class that carries the provider and gives no update() of its own:
    // the provider has no form for a span of const bytes, which is the
    // class's primitive. A form of the provider's own (in the first
    // version of DESIGN 826's change) was picked over a program's
    // update(const slice<const byte>&) and called itself for ever: the
    // programs of docs/sgcl/hash/family/hasher.md and
    // mixin/hasher/README.md hung
    struct NoPrimitive : hash::mixin::hasher<NoPrimitive> {
        uint8_t value() const noexcept { return 0; }
    };

    template<class H, class B>
    concept UpdatesWith = requires(H& h, B b) { h.update(b); };

    // RefHasher::of in a frame of its own, its result as of() gives it;
    // then a frame laid where that one lay, written over: a reference into
    // the dropped hasher reads whatever lies there (0 in the Release run
    // over 828d49617), not the sum
    SGCL_NOINLINE decltype(auto) ref_of(span<const byte> data) {
        return RefHasher::of(data);
    }

    SGCL_NOINLINE void write_over_the_stack() {
        volatile uint8_t junk[512];
        for (size_t i = 0; i < sizeof(junk); ++i) {
            junk[i] = 0x5b;
        }
    }

    // The contract and no line: no member
    struct LookAlike {
        static constexpr size_t digest_size = 1;
        void update(span<const byte>) noexcept {}
        uint8_t value() const noexcept { return 0; }
        array<byte, 1> digest() const noexcept { return {}; }
        void reset() noexcept {}
    };

    // The line and the provider, without digest_size: no member
    struct Liar : hash::mixin::hasher<Liar> {
        using families = sgcl::families<hash::family::hasher>;
        void update(span<const byte>) noexcept {}
        uint8_t value() const noexcept { return 0; }
        array<byte, 1> digest() const noexcept { return {}; }
        void reset() noexcept {}
    };

    // A program's consistent hash with only the contract: the first node
    // added is every key's
    struct MinNodes {
        using families = sgcl::families<hash::family::consistent_hash>;
        void add(const string& node, int = 1) {
            for (const auto& n : list) {
                if (n == node) {
                    return;
                }
            }
            list.push_back(node);
        }
        bool remove(const string& node) noexcept {
            for (size_t i = 0; i < list.size(); ++i) {
                if (list[i] == node) {
                    list.erase(list.begin() + std::ptrdiff_t(i));
                    return true;
                }
            }
            return false;
        }
        optional<string> pick(const string&) const noexcept {
            return list.empty() ? optional<string>() : optional<string>(list[0]);
        }
        vector<string> pick(const string&, size_t count) const {
            vector<string> out;
            for (size_t i = 0; i < list.size() && i < count; ++i) {
                out.push_back(list[i]);
            }
            return out;
        }
        size_t size() const noexcept { return list.size(); }
        bool empty() const noexcept { return list.empty(); }
        vector<string> nodes() const { return list; }
        MinNodes clone() const { return *this; }
        vector<string> list;
    };

    // The contract's methods of a consistent hash and no line
    struct ProgramNodes {
        void add(const string&) {}
        bool remove(const string&) noexcept { return false; }
        optional<string> pick(const string&) const noexcept { return nullopt; }
        vector<string> pick(const string&, size_t) const { return {}; }
        size_t size() const noexcept { return 0; }
        bool empty() const noexcept { return true; }
        vector<string> nodes() const { return {}; }
        ProgramNodes clone() const { return {}; }
    };

    // The bytes of a value or a digest as hex
    std::string hex(const auto& digest) {
        std::string out;
        char s[4];
        for (auto b : digest) {
            std::snprintf(s, sizeof s, "%02x", unsigned(b));
            out += s;
        }
        return out;
    }

    // The family's operations, as a function over any member takes them:
    // reset, update in two pieces, value and digest through the const form.
    // The result: the digest in hex, after checking that it has digest_size
    // bytes and that the value is the digest (an integer's bytes, most
    // significant first; a digest of bytes itself)
    std::string digest_of(const req::declares<hash::family::hasher> auto& h) {
        using H = std::remove_cvref_t<decltype(h)>;
        auto d = h.digest();
        EXPECT_EQ(d.size(), H::digest_size);
        auto v = h.value();
        if constexpr (std::is_integral_v<decltype(v)>) {
            uint64_t from_digest = 0;
            for (size_t i = d.size() > 8 ? d.size() - 8 : 0; i < d.size(); ++i) {
                from_digest = from_digest << 8 | uint64_t(d[i]);
            }
            EXPECT_EQ(from_digest, uint64_t(v));
        } else if constexpr (requires { v.begin(); }) {
            EXPECT_EQ(hex(v), hex(d));
        }   // a value of its own shape (murmur3_128's two words) is its class's
        return hex(d);
    }

    std::string through_family(req::declares<hash::family::hasher> auto& h, span<const byte> data) {
        h.update(data);   // what reset() drops
        h.reset();
        const size_t cut = data.size() / 2;
        h.update(span<const byte>(data.data(), cut));
        h.update(span<const byte>(data.data() + cut, data.size() - cut));
        return digest_of(h);
    }

    // The family's form of a template parameter: a hasher the function makes
    template<class H>
    requires req::declares<H, hash::family::hasher> && std::default_initializable<H>
    std::string made_here(span<const byte> data) {
        H h;
        h.update(data);
        return digest_of(h);
    }

    // of_file of a class, and of_file asked for another type than the class's
    template<class H>
    concept OfFile = requires(const string& p) { H::of_file(p); };

    template<class H>
    concept AsyncOfFile = requires(const string& p) { H::async_of_file(p); };

    // of() of bytes and of a text
    template<class H>
    concept OfBytes = requires(span<const byte> b) { H::of(b); };

    template<class H>
    concept OfText = requires(const string& s) { H::of(s); };

    template<class H, class X>
    concept OfFileAs = requires(const string& p) { H::template of_file<X>(p); };

    span<const byte> abc() {
        static const unsigned char text[3] = {'a', 'b', 'c'};
        return span<const byte>(reinterpret_cast<const byte*>(text), 3);
    }

    // The one-shot of a class, as hex of its digest's width
    template<class H, class... Args>
    std::string own_of(span<const byte> data, const Args&... args) {
        H h(args...);
        h.update(data);
        return hex(h.digest());
    }

    // Every operation of a consistent hash through the family's forms: the
    // count of the checks that held
    int nodes_ops(req::declares<hash::family::consistent_hash> auto& c) {
        int held = 0;
        held += c.empty() && c.size() == 0 && !c.pick(string("k")).has_value() && c.pick(string("k"), 2).empty();
        for (const char* n : {"a", "b", "c"}) {
            c.add(string(n));
        }
        held += !c.empty() && c.size() == 3 && c.nodes().size() == 3;
        const auto& view = c;
        auto one = view.pick(string("user:42"));
        auto two = view.pick(string("user:42"), 2);
        held += one.has_value() && two.size() == 2 && two[0] == *one;
        auto copy = view.clone();
        held += c.remove(string("b")) && !c.remove(string("b")) && c.size() == 2 && copy.size() == 3;
        auto all = view.pick(string("user:42"), 9);
        held += all.size() == 2;
        return held;
    }
}

// Membership: the 20 hashers of hash and the 19 of crypto, through the line
static_assert(req::declares<hash::adler32, hash::family::hasher> && req::declares<hash::crc, hash::family::hasher>);
static_assert(req::declares<hash::crc32, hash::family::hasher> && req::declares<hash::crc32c, hash::family::hasher>);
static_assert(req::declares<hash::crc64, hash::family::hasher> && req::declares<hash::crc64_iso, hash::family::hasher>);
static_assert(req::declares<hash::fnv32, hash::family::hasher> && req::declares<hash::fnv32a, hash::family::hasher>);
static_assert(req::declares<hash::fnv64, hash::family::hasher> && req::declares<hash::fnv64a, hash::family::hasher>);
static_assert(req::declares<hash::fnv128, hash::family::hasher> && req::declares<hash::fnv128a, hash::family::hasher>);
static_assert(req::declares<hash::maphash, hash::family::hasher> && req::declares<hash::siphash, hash::family::hasher>);
static_assert(req::declares<hash::murmur3_32, hash::family::hasher> && req::declares<hash::murmur3_128, hash::family::hasher>);
static_assert(req::declares<hash::xxh32, hash::family::hasher> && req::declares<hash::xxh64, hash::family::hasher>);
static_assert(req::declares<hash::xxh3_64, hash::family::hasher> && req::declares<hash::xxh3_128, hash::family::hasher>);
static_assert(req::declares<crypto::sha1, hash::family::hasher> && req::declares<crypto::sha224, hash::family::hasher>);
static_assert(req::declares<crypto::sha256, hash::family::hasher> && req::declares<crypto::sha384, hash::family::hasher>);
static_assert(req::declares<crypto::sha512, hash::family::hasher> && req::declares<crypto::sha512_256, hash::family::hasher>);
static_assert(req::declares<crypto::sha3_224, hash::family::hasher> && req::declares<crypto::sha3_256, hash::family::hasher>);
static_assert(req::declares<crypto::sha3_384, hash::family::hasher> && req::declares<crypto::sha3_512, hash::family::hasher>);
static_assert(req::declares<crypto::blake2b_512, hash::family::hasher> && req::declares<crypto::blake2b_384, hash::family::hasher>);
static_assert(req::declares<crypto::blake2b_256, hash::family::hasher> && req::declares<crypto::blake2s_256, hash::family::hasher>);
static_assert(req::declares<crypto::blake2s_128, hash::family::hasher> && req::declares<crypto::blake3, hash::family::hasher>);
static_assert(req::declares<crypto::md5, hash::family::hasher> && req::declares<crypto::aes_cmac, hash::family::hasher>);
static_assert(req::declares<crypto::hmac<crypto::sha256>, hash::family::hasher> && req::declares<crypto::hmac<crypto::sha3_512>, hash::family::hasher>);
static_assert(req::declares<const crypto::sha256&, hash::family::hasher>);   // through the reference, as auto& sees it
static_assert(req::declares<MinHasher, hash::family::hasher> && req::declares<sum8, hash::family::hasher>);

// Refused: the look-alike (no line), the liar (no contract), KMAC (the
// provider, no line: its tag's length is chosen at run time), a SHAKE (no
// fixed output), an AEAD, a consistent hash, a plain type
static_assert(!req::declares<LookAlike, hash::family::hasher> && !req::declares<Liar, hash::family::hasher>);
static_assert(!req::declares<crypto::kmac128, hash::family::hasher> && !req::declares<crypto::kmac256, hash::family::hasher>);
static_assert(std::derived_from<crypto::kmac128, hash::mixin::hasher<crypto::kmac128>>);
static_assert(!req::declares<crypto::shake128, hash::family::hasher> && !req::declares<crypto::aes_gcm, hash::family::hasher>);
static_assert(!req::declares<hash::ring, hash::family::hasher> && !req::declares<int, hash::family::hasher>);

// The consistent hashes; refused the look-alike, a hasher and a plain type
static_assert(req::declares<hash::rendezvous, hash::family::consistent_hash> && req::declares<hash::ring, hash::family::consistent_hash>);
static_assert(req::declares<MinNodes, hash::family::consistent_hash>);
static_assert(!req::declares<ProgramNodes, hash::family::consistent_hash> && !req::declares<hash::crc32, hash::family::consistent_hash>);
static_assert(!req::declares<string, hash::family::consistent_hash>);

// The provider in the form of MIXINS.md §6: a public default constructor, no
// copy from outside; its members' shapes unchanged (one byte of sum8 over the
// empty base, trivially copyable values, aggregates' copies noexcept)
static_assert(std::is_default_constructible_v<hash::mixin::hasher<sum8>>);
static_assert(!std::is_copy_constructible_v<hash::mixin::hasher<sum8>> && !std::is_copy_assignable_v<hash::mixin::hasher<sum8>>);
static_assert(sizeof(sum8) == 1 && std::is_trivially_copyable_v<sum8> && std::is_nothrow_copy_constructible_v<sum8>);
static_assert(std::is_trivially_copyable_v<hash::crc32> && std::is_trivially_copyable_v<crypto::sha256>);
static_assert(std::is_empty_v<hash::mixin::hasher<sum8>>);

// of_file names its result at the call; the class's own type only
static_assert(std::same_as<decltype(sum8::of_file(std::declval<const string&>())), expected<uint8_t, io::error>>);
static_assert(std::same_as<decltype(hash::crc32::of(abc())), uint32_t>);
static_assert(std::same_as<decltype(hash::xxh3_128::of(abc(), uint64_t(1))), array<byte, 16>>);
static_assert(!OfFileAs<hash::crc32, hash::adler32> && OfFileAs<hash::crc32, hash::crc32>);
static_assert(!OfFile<hash::siphash> && OfFile<hash::crc32>);   // no hasher without a key
static_assert(noexcept(sum8::async_of_file(std::declval<const string&>())));
// of() and of_file() of a class whose value() gives a reference: a value
static_assert(std::same_as<decltype(RefHasher::of(abc())), array<byte, 1>>);
static_assert(!std::is_reference_v<decltype(RefHasher::of("abc"))> && !std::is_reference_v<decltype(ref_of(abc()))>);
static_assert(std::same_as<decltype(RefHasher::of_file(std::declval<const string&>())), expected<array<byte, 1>, io::error>>);
// a value() that gives a C array: a member, with no of() and no of_file()
static_assert(req::declares<CArrayHasher, hash::family::hasher>);
static_assert(OfBytes<RefHasher> && OfText<RefHasher> && OfFile<RefHasher> && AsyncOfFile<RefHasher>);
static_assert(!OfBytes<CArrayHasher> && !OfText<CArrayHasher> && !OfFile<CArrayHasher> && !AsyncOfFile<CArrayHasher>);
// the span of const bytes reaches only the class's primitive; a span the
// caller may write is the provider's, passed on as read-only bytes
static_assert(!UpdatesWith<NoPrimitive, span<const byte>>);
static_assert(UpdatesWith<sum8, span<const byte>> && UpdatesWith<sum8, span<byte>> && UpdatesWith<RefHasher, span<byte>>);

// The handles among the members join the atomic protocol
static_assert(req::handle<hash::rendezvous> && req::handle<hash::ring>);
static_assert(std::is_standard_layout_v<hash::ring> && sizeof(hash::ring) == sizeof(tracked_ptr<void>));

TEST(HashFamilies_Tests, EveryOperationOnEveryHasher) {
    // Go's and zlib's rows over the random pattern of 19 bytes
    auto data = hash_test::pattern(0, 19);
    auto bytes = hash_test::bytes(data);
    const hash_vectors::Row* row = nullptr;
    for (const auto& r : hash_vectors::rows) {
        if (r.pattern == 0 && r.length == 19) {
            row = &r;
        }
    }
    ASSERT_NE(row, nullptr);
    {
        hash::crc32 a;
        hash::crc32c b;
        hash::crc64 c;
        hash::crc64_iso d;
        hash::adler32 e;
        EXPECT_EQ(through_family(a, bytes), text(row->crc32));
        EXPECT_EQ(through_family(b, bytes), text(row->crc32c));
        EXPECT_EQ(through_family(c, bytes), text(row->crc64));
        EXPECT_EQ(through_family(d, bytes), text(row->crc64_iso));
        EXPECT_EQ(through_family(e, bytes), text(row->adler32));
    }
    {
        hash::fnv32 a;
        hash::fnv32a b;
        hash::fnv64 c;
        hash::fnv64a d;
        hash::fnv128 e;
        hash::fnv128a f;
        EXPECT_EQ(through_family(a, bytes), text(row->fnv32));
        EXPECT_EQ(through_family(b, bytes), text(row->fnv32a));
        EXPECT_EQ(through_family(c, bytes), text(row->fnv64));
        EXPECT_EQ(through_family(d, bytes), text(row->fnv64a));
        EXPECT_EQ(through_family(e, bytes), hash_test::text128(row->fnv128_high, row->fnv128_low));
        EXPECT_EQ(through_family(f, bytes), hash_test::text128(row->fnv128a_high, row->fnv128a_low));
        EXPECT_EQ(made_here<hash::fnv64a>(bytes), text(row->fnv64a));
    }
    // xxhsum's of "abc"
    {
        hash::xxh32 a;
        hash::xxh64 b;
        hash::xxh3_64 c;
        hash::xxh3_128 d;
        EXPECT_EQ(through_family(a, abc()), "32d153ff");
        EXPECT_EQ(through_family(b, abc()), "44bc2cf5ad770999");
        EXPECT_EQ(through_family(c, abc()), "78af5f94892f3950");
        EXPECT_EQ(through_family(d, abc()), "06b05ab6733a618578af5f94892f3950");
    }
    // the CRC of a model: CRC-32/ISO-HDLC is zlib's crc32 ("abc": 352441c2),
    // in the eight bytes of crc's digest
    {
        hash::crc h(hash::crc_model::crc32_iso_hdlc);
        EXPECT_EQ(through_family(h, abc()), "00000000352441c2");
        hash::crc other(hash::crc_model::crc64_nvme);
        EXPECT_EQ(through_family(other, bytes), own_of<hash::crc>(bytes, hash::crc_model::crc64_nvme));
    }
    // held to the class's own one-shot (their suites check the oracles)
    {
        hash::murmur3_32 a;
        hash::murmur3_128 b;
        hash::maphash c;
        hash::siphash d(hash_test::sip_key());
        EXPECT_EQ(through_family(a, bytes), text(hash::murmur3_32::of(bytes)));
        EXPECT_EQ(through_family(b, bytes), own_of<hash::murmur3_128>(bytes));
        EXPECT_EQ(through_family(d, bytes), text(hash::siphash::of(bytes, hash_test::sip_key())));
        hash::maphash same = c;   // the same seed: a copy
        same.update(bytes);
        EXPECT_EQ(through_family(c, bytes), text(same.value()));
    }
}

TEST(HashFamilies_Tests, EveryOperationOnEveryHasherOfCrypto) {
    // Python's hashlib of "abc"
    crypto::sha1 s1;
    crypto::sha224 s224;
    crypto::sha256 s256;
    crypto::sha384 s384;
    crypto::sha512 s512;
    crypto::sha512_256 s512_256;
    EXPECT_EQ(through_family(s1, abc()), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(through_family(s224, abc()), "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7");
    EXPECT_EQ(through_family(s256, abc()), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(through_family(s384, abc()), "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
    EXPECT_EQ(through_family(s512, abc()), "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    EXPECT_EQ(through_family(s512_256, abc()), "53048e2681941ef99b2e29b76b4c7dabe4c2d0c634fc6d46e0e2f13107e7af23");
    crypto::sha3_224 t224;
    crypto::sha3_256 t256;
    crypto::sha3_384 t384;
    crypto::sha3_512 t512;
    EXPECT_EQ(through_family(t224, abc()), "e642824c3f8cf24ad09234ee7d3c766fc9a3a5168d0c94ad73b46fdf");
    EXPECT_EQ(through_family(t256, abc()), "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532");
    EXPECT_EQ(through_family(t384, abc()), "ec01498288516fc926459f58e2c6ad8df9b473cb0fc08c2596da7cf0e49be4b298d88cea927ac7f539f1edf228376d25");
    EXPECT_EQ(through_family(t512, abc()), "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e10e116e9192af3c91a7ec57647e3934057340b4cf408d5a56592f8274eec53f0");
    crypto::blake2b_512 b512;
    crypto::blake2b_384 b384;
    crypto::blake2b_256 b256;
    crypto::blake2s_256 bs256;
    crypto::blake2s_128 bs128;
    EXPECT_EQ(through_family(b512, abc()), "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d17d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
    EXPECT_EQ(through_family(b384, abc()), "6f56a82c8e7ef526dfe182eb5212f7db9df1317e57815dbda46083fc30f54ee6c66ba83be64b302d7cba6ce15bb556f4");
    EXPECT_EQ(through_family(b256, abc()), "bddd813c634239723171ef3fee98579b94964e3bb1cb3e427262c8c068d52319");
    EXPECT_EQ(through_family(bs256, abc()), "508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982");
    EXPECT_EQ(through_family(bs128, abc()), "aa4938119b1dc7b87cbad0ffd200d0ae");
    crypto::md5 m;
    EXPECT_EQ(through_family(m, abc()), "900150983cd24fb0d6963f7d28e17f72");
    EXPECT_EQ(made_here<crypto::sha256>(abc()), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // hmac-sha256 with the key "key": Python's hmac; reset() keeps the key
    static const unsigned char key[3] = {'k', 'e', 'y'};
    crypto::hmac<crypto::sha256> mac(span<const byte>(reinterpret_cast<const byte*>(key), 3));
    EXPECT_EQ(through_family(mac, abc()), "9c196e32dc0175f86f4b1cb89289d6619de6bee699e4c378e68309ed97a1a6ab");
    // AES-CMAC: RFC 4493 §4's key and 16-byte message (openssl's tag)
    static const unsigned char cmac_key[16] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6, 0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
    static const unsigned char message[16] = {0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a};
    crypto::aes_cmac cmac(span<const byte>(reinterpret_cast<const byte*>(cmac_key), 16));
    EXPECT_EQ(through_family(cmac, span<const byte>(reinterpret_cast<const byte*>(message), 16)), "070a16b46b4d4144f79bdd9dd04a287c");
    // blake3: held to its own one-shot
    crypto::blake3 b3;
    EXPECT_EQ(through_family(b3, abc()), hex(crypto::blake3::of(abc())));
}

TEST(HashFamilies_Tests, EveryOperationOnTheMinimalHasher) {
    // 97 + 98 + 99 = 294, 38 modulo 256: 0x26
    MinHasher h;
    EXPECT_EQ(through_family(h, abc()), "26");
    EXPECT_EQ(made_here<MinHasher>(abc()), "26");
    EXPECT_EQ(through_family(h, span<const byte>()), "00");
}

TEST(HashFamilies_Tests, TheProvidersFormsOnAProgramsHasher) {
    // Every form of update, each hashing "abc"'s bytes: 0x26
    const string s = "abc";
    const char literal[] = "abc";
    const char* pointer = literal;
    const std::string std_string = "abc";
    const std::string_view view = "abc";
    const array<byte, 3> digest = {byte('a'), byte('b'), byte('c')};
    std::span<const byte> span(digest.data(), digest.size());
    int forms = 0;
    auto expect_abc = [&](auto&& feed) {
        sum8 h;
        feed(h);
        EXPECT_EQ(h.value(), 0x26) << "form " << forms;
        ++forms;
    };
    expect_abc([&](sum8& h) { h.update(s); });
    expect_abc([&](sum8& h) { h.update(s.as_slice()); });
    expect_abc([&](sum8& h) { h.update(literal); });
    expect_abc([&](sum8& h) { h.update(pointer); });
    expect_abc([&](sum8& h) { h.update(std_string); });
    expect_abc([&](sum8& h) { h.update(view); });
    expect_abc([&](sum8& h) { h.update(digest); });
    expect_abc([&](sum8& h) { h.update(span); });
    expect_abc([&](sum8& h) { h.update(abc()); });
    EXPECT_EQ(forms, 9);
    // of() of bytes, text and a literal: no state of the caller's
    EXPECT_EQ(sum8::of(abc()), 0x26);
    EXPECT_EQ(sum8::of("abc"), 0x26);
    EXPECT_EQ(sum8::of(s), 0x26);
    EXPECT_EQ(sum8::of(""), 0);
    // copy_from: a stream read to its end, the bytes counted
    io::buffer b(abc());
    sum8 h;
    auto n = h.copy_from(b);
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 3u);
    EXPECT_EQ(h.value(), 0x26);
    // of_file and async_of_file: a file of the test's own dir
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "hash-families-*");
    ASSERT_TRUE(dir);
    string path = io::path::join(*dir, "abc.bin");
    ASSERT_TRUE(io::write_file(path, abc()));
    auto f = sum8::of_file(path);
    ASSERT_TRUE(f);
    EXPECT_EQ(*f, 0x26);
    auto missing = sum8::of_file(io::path::join(*dir, "missing.bin"));
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    auto t = async::spawn([path]() -> async::task<int> {
        auto v = co_await sum8::async_of_file(path);
        if (!v) {
            co_return -1;
        }
        sum8 other;
        io::buffer again(abc());
        auto copied = co_await other.async_copy_from(again);
        co_return copied && *copied == 3 && other.value() == *v ? int(*v) : -2;
    });
    EXPECT_EQ(t.wait(), 0x26);
    async::scheduler::stop();
    io::remove_all(*dir);
}

TEST(HashFamilies_Tests, ASpanOfMutableBytesReachesTheClasssPrimitive) {
    array<byte, 3> data = {byte('a'), byte('b'), byte('c')};
    sum8 h;
    h.update(span<byte>(data));
    EXPECT_EQ(h.value(), 0x26);   // 0x61 + 0x62 + 0x63 = 0x126, mod 256
    h.update(span<const byte>(data));
    EXPECT_EQ(h.value(), 0x4c);
}

TEST(HashFamilies_Tests, OfGivesAValueWhereValueGivesAReference) {
    // 97 + 98 + 99 = 294, 38 modulo 256: 0x26, read after the frame of()
    // ran in is written over
    decltype(auto) sum = ref_of(abc());
    write_over_the_stack();
    EXPECT_EQ(uint8_t(sum[0]), 0x26);
    EXPECT_EQ(uint8_t(RefHasher::of("abc")[0]), 0x26);
    EXPECT_EQ(uint8_t(RefHasher::of(span<const byte>())[0]), 0);
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "hash-families-ref-*");
    ASSERT_TRUE(dir);
    string path = io::path::join(*dir, "abc.bin");
    ASSERT_TRUE(io::write_file(path, abc()));
    auto f = RefHasher::of_file(path);
    ASSERT_TRUE(f);
    EXPECT_EQ(uint8_t((*f)[0]), 0x26);
    io::remove_all(*dir);
}

TEST(HashFamilies_Tests, EveryOperationOnTheConsistentHashes) {
    hash::rendezvous r;
    hash::ring g;
    MinNodes m;
    EXPECT_EQ(nodes_ops(r), 5);
    EXPECT_EQ(nodes_ops(g), 5);
    EXPECT_EQ(nodes_ops(m), 5);
    // the minimal class's own answers: the first node added is every key's
    EXPECT_EQ(m.pick(string("any")), optional<string>(string("a")));
    // the members' answers through the form are their own
    for (const char* k : {"", "k", "user:42"}) {
        const auto& cr = r;
        const auto& cg = g;
        EXPECT_EQ(cr.pick(string(k)), r.pick(string(k)));
        EXPECT_EQ(cg.pick(string(k), 2), g.pick(string(k), 2));
    }
}

TEST(HashFamilies_Tests, TheConsistentHashesAreHandlesOfTheAtomicProtocol) {
    hash::ring a;
    a.add("a");
    hash::ring b;
    b.add("b");
    b.add("c");
    atomic<hash::ring> shared(a);
    EXPECT_EQ(shared.load().size(), 1u);
    shared.store(b);
    hash::ring loaded = shared.load();
    loaded.add("d");   // a copy shares the nodes: the same state
    EXPECT_EQ(b.size(), 3u);
    hash::ring expected = a;   // not what is there: the exchange fails and loads b
    EXPECT_FALSE(shared.compare_exchange_strong(expected, a));
    EXPECT_EQ(expected.size(), 3u);
    EXPECT_TRUE(shared.compare_exchange_strong(expected, a));
    EXPECT_EQ(shared.load().size(), 1u);
    hash::rendezvous r;
    r.add("x");
    hash::rendezvous slot;
    atomic_ref<hash::rendezvous> ref(slot);
    ref.store(r);
    EXPECT_EQ(slot.size(), 1u);
    hash::rendezvous previous = ref.exchange(hash::rendezvous());
    EXPECT_EQ(previous.size(), 1u);
    EXPECT_TRUE(slot.empty());
}
