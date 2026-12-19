//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zstd::dictionary::train: dictionaries of zstd's format made from samples,
// read back by our parser and by libzstd (the frames compressed with them
// decompressed by ZSTD_decompress_usingDict, the bytes loaded by
// ZSTD_createDDict), their ratio held against libzstd's own trainer
// (ZDICT_trainFromBuffer) on the same samples; the options, the limits, the
// errors, bytes() of parsed and trained dictionaries.
#include <tests/compress/common.h>

#if SGCL_TEST_ZSTD
#include <zdict.h>
#include <zstd.h>
#endif

#include <random>
#include <stdexcept>

using namespace compress_test;

namespace {
    using Dictionary = sgcl::compress::zstd::dictionary;

    // Records of one shape: JSON with fields that repeat and values that do not
    std::vector<std::string> records(size_t n, uint32_t seed) {
        static const char* names[] = {"alice", "bob", "carol", "dave", "erin", "frank", "grace", "heidi"};
        static const char* roles[] = {"reader", "writer", "admin", "guest"};
        std::mt19937 rng(seed);
        std::vector<std::string> out;
        for (size_t i = 0; i < n; ++i) {
            std::string r = "{\"id\":" + std::to_string(i) + ",\"name\":\"" + names[rng() % 8] + std::to_string(rng() % 10000) +
                            "\",\"email\":\"" + names[rng() % 8] + "@example.com\",\"active\":" + (rng() % 2 ? "true" : "false") +
                            ",\"role\":\"" + roles[rng() % 4] + "\",\"score\":" + std::to_string(rng() % 10000) + ",\"tags\":[\"t" +
                            std::to_string(rng() % 7) + "\",\"t" + std::to_string(rng() % 7) + "\"]}";
            out.push_back(r);
        }
        return out;
    }

    sgcl::vector<sgcl::slice<const std::byte>> slices(const std::vector<std::string>& v) {
        sgcl::vector<sgcl::slice<const std::byte>> out;
        for (const auto& s : v) {
            out.push_back(bytes(s));
        }
        return out;
    }

    size_t compressed(const std::vector<std::string>& v, const Dictionary& d) {
        size_t total = 0;
        for (const auto& s : v) {
            total += compress::zstd::compress(bytes(s), {.dictionary = d}).size();
        }
        return total;
    }
}

// A trained dictionary: of zstd's format, at most the size, its id; every
// record compressed with it decompresses to itself, far smaller than alone
TEST(ZstdTrain_Tests, TrainedDictionariesWork) {
    auto recs = records(2000, 1);
    auto d = Dictionary::train(slices(recs), 16384, {.id = 123456});
    ASSERT_TRUE(d) << std::string_view(d.error().message());
    EXPECT_EQ(d->id(), 123456u);
    auto b = d->bytes();
    EXPECT_LE(b.size(), 16384u);
    EXPECT_GT(b.size(), 1000u);
    EXPECT_EQ(text(b).substr(0, 4), std::string("\x37\xa4\x30\xec", 4));   // the magic, little-endian
    size_t alone = 0;
    for (const auto& s : recs) {
        alone += compress::zstd::compress(bytes(s)).size();
        auto f = compress::zstd::compress(bytes(s), {.dictionary = *d});
        EXPECT_EQ(compress::zstd::dictionary_id(f), 123456u);
        auto back = compress::zstd::decompress(f, {.dictionary = *d});
        ASSERT_TRUE(back);
        ASSERT_EQ(text(*back), s);
    }
    EXPECT_LT(compressed(recs, *d) * 2, alone);
    // the bytes parse back to the same dictionary
    auto again = Dictionary::parse(b);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->id(), d->id());
    EXPECT_EQ(again->size(), d->size());
    EXPECT_EQ(text(again->bytes()), text(b));
}

// The same samples and id give the same bytes; a random id when none is given
TEST(ZstdTrain_Tests, DeterministicAndIds) {
    auto recs = records(300, 2);
    auto a = Dictionary::train(slices(recs), 4096, {.id = 77});
    auto b = Dictionary::train(slices(recs), 4096, {.id = 77});
    ASSERT_TRUE(a && b);
    EXPECT_EQ(text(a->bytes()), text(b->bytes()));
    auto r1 = Dictionary::train(slices(recs), 4096);
    auto r2 = Dictionary::train(slices(recs), 4096);
    ASSERT_TRUE(r1 && r2);
    EXPECT_GE(r1->id(), 32768u);
    EXPECT_LT(r1->id(), 1u << 31);
    EXPECT_NE(r1->id(), r2->id());   // once in 2^31 the same
}

// The options: k given (no search), d of 6, other levels; each gives a
// dictionary that works
TEST(ZstdTrain_Tests, Options) {
    auto recs = records(500, 3);
    for (unsigned k : {16u, 64u, 200u, 2048u}) {
        for (unsigned dm : {6u, 8u}) {
            for (int level : {1, 3, 9, 19}) {
                auto d = Dictionary::train(slices(recs), 8192, {.id = 9, .level = level, .k = k, .d = dm});
                ASSERT_TRUE(d) << k << " " << dm << " " << level;
                EXPECT_LE(d->bytes().size(), 8192u);
                auto f = compress::zstd::compress(bytes(recs[17]), {.dictionary = *d});
                auto back = compress::zstd::decompress(f, {.dictionary = *d});
                ASSERT_TRUE(back) << k << " " << dm << " " << level;
                EXPECT_EQ(text(*back), recs[17]);
            }
        }
    }
    EXPECT_THROW((void)Dictionary::train(slices(recs), 255), std::invalid_argument);
    EXPECT_THROW((void)Dictionary::train(slices(recs), 4096, {.level = 0}), std::invalid_argument);
    EXPECT_THROW((void)Dictionary::train(slices(recs), 4096, {.level = 23}), std::invalid_argument);
    EXPECT_THROW((void)Dictionary::train(slices(recs), 4096, {.k = 15}), std::invalid_argument);
    EXPECT_THROW((void)Dictionary::train(slices(recs), 4096, {.k = 2049}), std::invalid_argument);
    EXPECT_THROW((void)Dictionary::train(slices(recs), 4096, {.d = 7}), std::invalid_argument);
}

// Too few samples, or too few bytes: errc::invalid_argument; the edges just past
TEST(ZstdTrain_Tests, TooLittleToTrainOn) {
    std::vector<std::string> four = {"a record", "another", "one more", "the last"};
    auto e = Dictionary::train(slices(four), 4096);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), compress::errc::invalid_argument);
    std::vector<std::string> tiny = {"a", "b", "", "c", "d", "e", ""};
    auto t = Dictionary::train(slices(tiny), 4096);
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), compress::errc::invalid_argument);
    // five samples, eight bytes: a dictionary, however small
    std::vector<std::string> five = {"ab", "cd", "ef", "gh", ""};
    auto f = Dictionary::train(slices(five), 4096);
    ASSERT_TRUE(f) << std::string_view(f.error().message());
    auto frame = compress::zstd::compress(bytes(std::string("abcdefgh")), {.dictionary = *f});
    auto back = compress::zstd::decompress(frame, {.dictionary = *f});
    ASSERT_TRUE(back);
    EXPECT_EQ(text(*back), "abcdefgh");
    // samples of random bytes: nothing worth keeping, a working dictionary all the same
    std::mt19937 rng(4);
    std::vector<std::string> noise;
    for (int i = 0; i < 50; ++i) {
        std::string s(300, '\0');
        for (auto& c : s) {
            c = char(rng());
        }
        noise.push_back(s);
    }
    auto n = Dictionary::train(slices(noise), 4096);
    ASSERT_TRUE(n);
    auto nf = compress::zstd::compress(bytes(noise[3]), {.dictionary = *n});
    auto nb = compress::zstd::decompress(nf, {.dictionary = *n});
    ASSERT_TRUE(nb);
    EXPECT_EQ(text(*nb), noise[3]);
}

// bytes(): none for no dictionary, the input of a parsed one as it was
TEST(ZstdTrain_Tests, Bytes) {
    EXPECT_TRUE(Dictionary().bytes().empty());
    Dictionary raw(bytes(std::string("some raw content")));
    EXPECT_EQ(text(raw.bytes()), "some raw content");
    EXPECT_EQ(raw.size(), 16u);
}

#if SGCL_TEST_ZSTD
// libzstd reads what we make: the dictionary's bytes as a DDict, our frames
// decompressed with it; and libzstd's frames made with our dictionary read by us
TEST(ZstdTrain_Tests, LibzstdReadsOurDictionaries) {
    auto recs = records(1500, 5);
    auto d = Dictionary::train(slices(recs), 32768, {.id = 4242});
    ASSERT_TRUE(d);
    auto b = d->bytes();
    EXPECT_EQ(ZDICT_getDictID(b.data(), b.size()), 4242u);
    EXPECT_FALSE(ZDICT_isError(ZDICT_getDictHeaderSize(b.data(), b.size())));
    ZSTD_DDict* dd = ZSTD_createDDict(b.data(), b.size());
    ASSERT_NE(dd, nullptr);
    ZSTD_DCtx* dctx = ZSTD_createDCtx();
    ZSTD_CDict* cd = ZSTD_createCDict(b.data(), b.size(), 3);
    ASSERT_NE(cd, nullptr);
    ZSTD_CCtx* cctx = ZSTD_createCCtx();
    for (size_t i = 0; i < recs.size(); i += 7) {
        const auto& s = recs[i];
        auto f = compress::zstd::compress(bytes(s), {.dictionary = *d});
        std::string out(s.size() + 64, '\0');
        size_t n = ZSTD_decompress_usingDDict(dctx, out.data(), out.size(), f.data(), f.size(), dd);
        ASSERT_FALSE(ZSTD_isError(n)) << ZSTD_getErrorName(n);
        out.resize(n);
        EXPECT_EQ(out, s);
        std::string zf(ZSTD_compressBound(s.size()), '\0');
        size_t m = ZSTD_compress_usingCDict(cctx, zf.data(), zf.size(), s.data(), s.size(), cd);
        ASSERT_FALSE(ZSTD_isError(m));
        zf.resize(m);
        auto back = compress::zstd::decompress(bytes(zf), {.dictionary = *d});
        ASSERT_TRUE(back);
        EXPECT_EQ(text(*back), s);
    }
    ZSTD_freeCCtx(cctx);
    ZSTD_freeCDict(cd);
    ZSTD_freeDCtx(dctx);
    ZSTD_freeDDict(dd);
}

// The ratio against libzstd's trainer on the same samples, both used by
// our compressor: within a few percent
TEST(ZstdTrain_Tests, RatioAgainstLibzstd) {
    for (uint32_t seed : {6u, 7u}) {
        auto recs = records(2000, seed);
        std::string all;
        std::vector<size_t> sizes;
        for (const auto& s : recs) {
            all += s;
            sizes.push_back(s.size());
        }
        for (size_t size : {size_t(4096), size_t(16384), size_t(112640)}) {
            std::string zd(size, '\0');
            size_t n = ZDICT_trainFromBuffer(zd.data(), zd.size(), all.data(), sizes.data(), unsigned(sizes.size()));
            ASSERT_FALSE(ZDICT_isError(n)) << ZDICT_getErrorName(n);
            zd.resize(n);
            Dictionary theirs(bytes(zd));
            auto ours = Dictionary::train(slices(recs), size);
            ASSERT_TRUE(ours);
            const size_t a = compressed(recs, *ours), b = compressed(recs, theirs);
            EXPECT_LT(double(a), double(b) * 1.05) << size << ": ours " << a << ", libzstd's " << b;
        }
    }
}
#endif
