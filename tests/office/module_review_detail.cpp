//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The office module review's fixes (DESIGN 1012), white box: the one bound
// of every part the module reads (part_bound, C2), the exact inflate of
// an entry no tag authenticated (inflate_exact, C1) and to_json's parts by
// the bytes its batch holds (C3), at their edges
#include <tests/office/common.h>
#include <src/office/arrow_state.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>

#include <string>
#include <utility>
#include <vector>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    std::string str(const sgcl::vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }
}

// The bound itself (white box), at its edges: max_ratio times the stored
// bytes, 1 KiB at least, max_part_bytes at most; a stored entry its own
// bytes; no overflow at 2^64
TEST(OfficeModuleReviewDetail, PartBoundAtItsEdges) {
    office::detail::PartLimits l;
    EXPECT_EQ(office::detail::part_bound(5000, false, l), 5'000'000u);
    EXPECT_EQ(office::detail::part_bound(1, false, l), 1024u);
    EXPECT_EQ(office::detail::part_bound(0, false, l), 1024u);
    EXPECT_EQ(office::detail::part_bound(5000, true, l), 5000u);
    EXPECT_EQ(office::detail::part_bound(UINT64_MAX, false, l), l.max_part_bytes);
    EXPECT_EQ(office::detail::part_bound(UINT64_MAX, true, l), l.max_part_bytes);
    EXPECT_EQ(office::detail::part_bound(uint64_t(3) << 30, false, l), l.max_part_bytes);
    l.max_ratio = 0;   // as 1
    EXPECT_EQ(office::detail::part_bound(5000, false, l), 5000u);
}

// inflate_exact (white box): a stream inflated whole and exactly — the
// limit at the byte, the manifest's size, a byte after the stream, a stream
// cut short — in both forms (kept, counted through its window)
TEST(OfficeModuleReviewDetail, InflateExactAtItsEdges) {
    std::string text(200000, '\0');
    uint32_t x = 7;
    for (auto& c : text) {
        x = x * 1664525u + 1013904223u;
        c = char('a' + (x >> 28));
    }
    auto deflated = sgcl::compress::flate::compress(bytes(text));
    auto span_of = [](const sgcl::vector<std::byte>& v) {
        return sgcl::span<const std::byte>(v.data(), v.size());
    };
    for (bool keep : {true, false}) {
        sgcl::vector<std::byte> out;
        auto* k = keep ? &out : nullptr;
        auto n = office::detail::inflate_exact(span_of(deflated), text.size(), sgcl::nullopt, k);
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, text.size());
        if (keep) {
            EXPECT_EQ(str(out), text);
        }
        EXPECT_FALSE(office::detail::inflate_exact(span_of(deflated), text.size() - 1, sgcl::nullopt, k));
        EXPECT_TRUE(office::detail::inflate_exact(span_of(deflated), UINT64_MAX, uint64_t(text.size()), k));
        EXPECT_FALSE(office::detail::inflate_exact(span_of(deflated), UINT64_MAX, uint64_t(text.size() + 1), k));
        EXPECT_FALSE(office::detail::inflate_exact(span_of(deflated), UINT64_MAX, uint64_t(text.size() - 1), k));
        auto longer = deflated;
        longer.push_back(std::byte{0});
        EXPECT_FALSE(office::detail::inflate_exact(span_of(longer), UINT64_MAX, sgcl::nullopt, k));   // a byte after the stream
        auto shorter = deflated;
        shorter.pop_back();
        EXPECT_FALSE(office::detail::inflate_exact(span_of(shorter), UINT64_MAX, sgcl::nullopt, k));
        sgcl::vector<std::byte> none;
        EXPECT_FALSE(office::detail::inflate_exact(span_of(none), UINT64_MAX, sgcl::nullopt, k));
        auto empty = sgcl::compress::flate::compress(bytes(std::string()));
        auto z = office::detail::inflate_exact(span_of(empty), 0, sgcl::nullopt, k);
        ASSERT_TRUE(z);
        EXPECT_EQ(*z, 0u);
    }
}


// to_json at its limit (white box: the bytes the batch holds read from its
// state): pyarrow's list of nulls in one row, a part for the list and one a
// null; held x 64 + 4096 parts made, one more refused
TEST(OfficeModuleReviewDetail, ToJsonAtItsLimit) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-review-c3-edge");
    auto column = [&](uint64_t items, sgcl::office::record_batch& keep) {
        auto path = (dir.path() / ("e" + std::to_string(items) + ".arrow")).string();
        auto r = py("arrow_oracle.py", "nulllist " + q(path) + " " + std::to_string(items) + " 1");
        EXPECT_EQ(r.code, 0) << r.out;
        auto reader = office::arrow_reader::from_bytes(bytes(slurp(path)));
        EXPECT_TRUE(reader);
        keep = *reader->batch(0);
        return *keep.column(0);
    };
    office::record_batch b;
    (void)column(1, b);
    const uint64_t held = office::detail::ArrowAccess::state(b)->held_bytes;
    ASSERT_GT(held, 0u);
    const uint64_t most = held * 64 + 4096 - 1;   // the list's part and its items
    auto at = column(most, b);
    ASSERT_EQ(office::detail::ArrowAccess::state(b)->held_bytes, held);   // the items take no byte
    auto made = at.to_json(0);
    ASSERT_TRUE(made) << made.error().message();
    EXPECT_EQ(made->size(), most);
    auto past = column(most + 1, b).to_json(0);
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().why(), office::error::reason::limit_exceeded);
}

namespace {
    const std::string DetailPw = "Password1234_";

    // A per-entry encrypted ODS of ours (PBKDF2 of 100 rounds), its sheet's
    // part well past the checksum's 1 KiB
    std::string encrypted_ods() {
        sgcl::io::buffer out;
        {
            office::workbook_write_options o{.format = office::workbook_format::ods, .password = sgcl::crypto::secret_text(std::string_view(DetailPw)), .spin_count = 100};
            auto w = office::workbook_writer::create(sgcl::io::writer(out), o);
            EXPECT_TRUE(w);
            EXPECT_TRUE(w->add_sheet("S"));
            uint32_t x = 2463534242u;
            for (int i = 0; i < 300; ++i) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                EXPECT_TRUE(w->write_row({int64_t(i), double(x % 100000) / 7.0, sgcl::string("r" + std::to_string(x))}));
            }
            EXPECT_TRUE(w->close());
        }
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    std::vector<std::pair<std::string, std::string>> stored_entries(const std::string& file) {
        auto z = sgcl::compress::zip::archive::from(bytes(file));
        EXPECT_TRUE(z);
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& e : z->entries()) {
            out.emplace_back(std::string(e.name.as_string_view()), str(*z->read(e)));
        }
        return out;
    }

    // The manifest's encrypted entries, in its order: decrypt_package's plan
    std::vector<std::string> plan_of(const std::string& file) {
        auto z = sgcl::compress::zip::archive::from(bytes(file));
        EXPECT_TRUE(z);
        auto m = office::detail::odf_manifest(*z, office::detail::PartLimits{});
        EXPECT_TRUE(m);
        std::vector<std::string> out;
        for (const auto& e : *m) {
            if (e.encryption) {
                out.push_back(e.path);
            }
        }
        return out;
    }
}

// Review R1, the work (white box, counters of the library's seam, never
// time): content.xml's padding byte given each of its 256 values, the file
// otherwise intact. decrypt_package derives the keys of the entries up to
// content.xml and no other (its failure ends the call there, before the
// next entry's key), and every value but the file's own — the 15 whose
// padding reads (a last byte of 1 to 16), the 240 whose does not — costs the same: the same blocks
// decrypted, the same bytes given to the checksum's digest and to the exact
// inflate. Before the fix a padding that did not read returned before the
// checksum and the inflate, and one that read went on to the next entries'
// keys (probe p3: 14 ms against 45 ms at PBKDF2 100 000)
TEST(OfficeModuleReviewDetail, AnEntrysPaddingCostsTheSame) {
    const std::string file = encrypted_ods();
    const auto plan = plan_of(file);
    size_t content = plan.size();
    for (size_t i = 0; i < plan.size(); ++i) {
        if (plan[i] == "content.xml") {
            content = i;
        }
    }
    ASSERT_LT(content, plan.size());
    ASSERT_LT(content + 1, plan.size());   // an entry after it, whose key a failure must not derive
    auto parts = stored_entries(file);
    std::string ct;
    for (const auto& [n, d] : parts) {
        if (n == "content.xml") {
            ct = d;
        }
    }
    ASSERT_GE(ct.size(), size_t(1024 + 64));
    const auto pw = sgcl::crypto::secret_text(std::string_view(DetailPw));
    struct Cost {
        uint64_t keys, blocks, hashed, inflated;
        bool operator==(const Cost&) const = default;
    };
    auto cost_of = [&](const std::string& f, bool& ok) {
        const uint64_t k0 = office::detail::key_derivations();
        const auto w0 = office::detail::odf_work();
        auto d = office::decrypt_package(bytes(f), pw);
        ok = d.has_value();
        const auto w1 = office::detail::odf_work();
        return Cost{office::detail::key_derivations() - k0, w1.blocks - w0.blocks, w1.hashed - w0.hashed, w1.inflated - w0.inflated};
    };
    bool ok = false;
    const Cost whole = cost_of(file, ok);
    ASSERT_TRUE(ok);
    EXPECT_EQ(whole.keys, plan.size());
    const size_t at = ct.size() - 17;
    sgcl::optional<Cost> first;
    size_t failed = 0;
    for (int v = 0; v < 256; ++v) {
        if (uint8_t(ct[at]) == v) {
            continue;
        }
        auto changed = parts;
        for (auto& [n, d] : changed) {
            if (n == "content.xml") {
                d[at] = char(v);
            }
        }
        const Cost c = cost_of(package(changed, true), ok);
        EXPECT_FALSE(ok) << v;
        failed += !ok;
        EXPECT_EQ(c.keys, content + 1) << v;   // no key after content.xml's
        if (!first) {
            first = c;
        }
        EXPECT_TRUE(c == *first) << v << ": keys " << c.keys << " blocks " << c.blocks << " hashed " << c.hashed << " inflated " << c.inflated;
    }
    EXPECT_EQ(failed, 255u);
    // the entries up to content.xml cost what they cost when the file reads
    EXPECT_LT(first->blocks, whole.blocks);
    EXPECT_GT(first->inflated, 0u);
}
