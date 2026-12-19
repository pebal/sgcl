//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The office module review's fixes (DESIGN 1012), review R2 and re-review
// D1, white box: arrow_column::to_json's bytes of text and its parts bounded
// by the bytes its batch holds, and what a batch read from a file holds: its
// message as stored and what decompression added, at most 16 times that
// (detail::arrow_held). The files are made by the library's own arrow_writer
// from a batch built here (a list<dictionary<int8, utf8>>, list<utf8_view> or
// list<null> column of one row, beside it, where a test says, a column "pad"
// of one large_binary value of zeros), then read back by the public reader:
// no oracle needed, the batch's layout is the format's (Arrow columnar
// format, "Dictionary-encoded Layout", "Variable-size List Layout",
// "Variable-size Binary View Layout", "Null Layout", from memory: the
// specification is not on disk)
#include <tests/office/common.h>
#include <tests/common/memory_meter.h>
#include <src/office/arrow_state.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    namespace detail = sgcl::office::detail;

    sgcl::vector<std::byte> raw_bytes(const void* p, size_t n) {
        const auto* b = static_cast<const std::byte*>(p);
        return sgcl::vector<std::byte>(b, b + n);
    }

    // The column "pad": large_binary, one value, compressible padding the
    // value read never touches (re-review D1: 30 MiB of zeros beside the
    // references raised the bounds of every column's values)
    office::arrow_field pad_field() {
        office::arrow_field f;
        f.name = sgcl::string("pad");
        f.type = office::arrow_type::large_binary;
        return f;
    }

    // Its node, of `value` (zeros when empty) or `bytes` zeros, a root of the batch
    void add_pad(detail::BatchData& b, const office::arrow_field& f, size_t bytes, const std::string& value = {}) {
        const std::string data = value.empty() ? std::string(bytes, '\0') : value;
        int64_t offsets[2] = {0, int64_t(data.size())};
        detail::ArrowNode n;
        n.field = &f;
        n.length = 1;
        n.b1 = detail::arrow_keep(b, raw_bytes(offsets, sizeof offsets));
        n.b2 = detail::arrow_keep(b, raw_bytes(data.data(), data.size()));
        b.roots.push_back(uint32_t(b.nodes.size()));
        b.nodes.push_back(n);
    }

    std::string written(const sgcl::vector<office::arrow_field>& schema, const sgcl::tracked_ptr<detail::BatchData>& b, office::arrow_compression c) {
        sgcl::io::buffer out;
        {
            auto w = office::arrow_writer::create(sgcl::io::writer(out), schema, {.compression = c});
            EXPECT_TRUE(w);
            EXPECT_TRUE(w->write(detail::ArrowAccess::batch(b)));
            EXPECT_TRUE(w->close());
        }
        auto o = out.data();
        return std::string(reinterpret_cast<const char*>(o.data()), o.size());
    }

    // An Arrow IPC file of one column "c", list<dictionary<int8, utf8>>, one
    // row: its items the indices given, into a dictionary of the strings
    // given; with `pad`, the column "pad" of that many zeros beside it
    std::string dictionary_file(const std::vector<std::string>& dict, const std::vector<int8_t>& items, office::arrow_compression c, size_t pad = 0) {
        office::arrow_field item;
        item.name = sgcl::string("item");
        item.type = office::arrow_type::utf8;
        item.dictionary = true;
        item.index_type = office::arrow_type::int8;
        office::arrow_field col;
        col.name = sgcl::string("c");
        col.type = office::arrow_type::list;
        col.children.push_back(item);
        sgcl::vector<office::arrow_field> schema;
        schema.push_back(col);
        if (pad) {
            schema.push_back(pad_field());
        }

        sgcl::tracked_ptr<detail::SchemaData> sd = sgcl::make_tracked<detail::SchemaData>();
        sd->fields = schema;
        office::arrow_field value = item;   // the dictionary's values: the field without its encoding
        value.dictionary = false;
        sd->dictionary_values.push_back(value);

        // the dictionary: one utf8 column of the strings
        sgcl::tracked_ptr<detail::BatchData> d = detail::ArrowAccess::new_batch();
        d->schema = sd;
        d->rows = dict.size();
        {
            std::vector<int32_t> offsets{0};
            std::string data;
            for (const auto& s : dict) {
                data += s;
                offsets.push_back(int32_t(data.size()));
            }
            detail::ArrowNode n;
            n.field = &sd->dictionary_values[0];
            n.length = dict.size();
            n.b1 = detail::arrow_keep(*d, raw_bytes(offsets.data(), offsets.size() * 4));
            n.b2 = detail::arrow_keep(*d, raw_bytes(data.data(), data.size()));
            d->nodes.push_back(n);
            d->roots.push_back(0);
        }
        // the record batch: the list's offsets, its items' indices
        sgcl::tracked_ptr<detail::BatchData> b = detail::ArrowAccess::new_batch();
        b->schema = sd;
        b->rows = 1;
        {
            int32_t offsets[2] = {0, int32_t(items.size())};
            detail::ArrowNode list;
            list.field = &sd->fields[0];
            list.length = 1;
            list.b1 = detail::arrow_keep(*b, raw_bytes(offsets, sizeof offsets));
            list.children.push_back(1);
            detail::ArrowNode idx;
            idx.field = &sd->fields[0].children[0];
            idx.length = items.size();
            idx.b1 = detail::arrow_keep(*b, raw_bytes(items.data(), items.size()));
            idx.dictionary = 0;
            b->nodes.push_back(list);
            b->nodes.push_back(idx);
            b->roots.push_back(0);
            sgcl::tracked_ptr<detail::DictionarySet> set = sgcl::make_tracked<detail::DictionarySet>();
            set->items.push_back(d);
            b->dictionaries = set;
        }
        if (pad) {
            add_pad(*b, sd->fields[1], pad);
        }
        return written(schema, b, c);
    }

    struct Read {
        office::record_batch batch;
        office::arrow_column column;
    };

    Read read_back(const std::string& file) {
        auto r = office::arrow_reader::from_bytes(bytes(file));
        EXPECT_TRUE(r);
        auto b = r->batch(0);
        EXPECT_TRUE(b);
        auto c = b->column(0);
        EXPECT_TRUE(c);
        return Read{*b, *c};
    }

    // The bytes the batch holds, as to_json counts them: its body and its dictionaries'
    uint64_t held_of(const office::record_batch& b) {
        auto d = detail::ArrowAccess::state(b);
        uint64_t held = d->held_bytes;
        if (d->dictionaries) {
            for (const auto& x : d->dictionaries->items) {
                held += x ? x->held_bytes : 0;
            }
        }
        return held;
    }

    const std::string BytesAnswer = "batch: to_json: a value past 64 bytes of text a byte its batch holds";
}

// The review's probe p8: one string of 1 MiB in the dictionary, 400
// references to it, Zstandard: a file of a few KB made 417 MB through
// to_json(0) (about 1 MiB a reference: the string copied at each). Now the
// text made is charged before each leaf: 400 MiB past 64 times what the
// batch holds (the file's few KB and at most 16 times them decompressed),
// refused; at most about 64 times that made first. Without compression the
// batch holds the 1 MiB: 40 references, 40 MiB of 64, made
TEST(OfficeModuleReviewJson, ReferencesToOneLongStringAreBounded) {
    const std::string file = dictionary_file({std::string(size_t(1) << 20, 'x')}, std::vector<int8_t>(400, 0), office::arrow_compression::zstd);
    EXPECT_LT(file.size(), 16384u);
    auto r = read_back(file);
    EXPECT_LE(held_of(r.batch), 17 * file.size());
    auto j = r.column.to_json(0);
    ASSERT_FALSE(j);
    EXPECT_EQ(j.error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(std::string(j.error().message().as_string_view()), BytesAnswer);
    // within the bound: 40 references, 40 MiB of 64
    auto within = read_back(dictionary_file({std::string(size_t(1) << 20, 'x')}, std::vector<int8_t>(40, 0), office::arrow_compression::none));
    auto made = within.column.to_json(0);
    ASSERT_TRUE(made) << made.error().message();
    EXPECT_EQ(made->size(), 40u);
}

// At the bound, one byte either side: the text a value makes at most 64
// times the bytes its batch holds plus 64 KiB. A dictionary of strings of
// 8193, 65, 2 and 1 bytes; 1024 references in one row, a of the first, b of
// the second, c of the third, the rest of the last: the file's sizes do not
// depend on which index an item holds, so held is measured once and a, b, c
// chosen to make exactly the bound, then one byte more
TEST(OfficeModuleReviewJson, TheTextBoundAtItsEdge) {
    const std::vector<std::string> dict = {std::string(8193, 'x'), std::string(65, 'y'), "zz", "w"};
    const size_t n = 1024;
    auto items = [&](size_t a, size_t b, size_t c) {
        std::vector<int8_t> v(n, 3);
        size_t k = 0;
        for (size_t i = 0; i < a; ++i) v[k++] = 0;
        for (size_t i = 0; i < b; ++i) v[k++] = 1;
        for (size_t i = 0; i < c; ++i) v[k++] = 2;
        return v;
    };
    const uint64_t held = held_of(read_back(dictionary_file(dict, items(0, 0, 0), office::arrow_compression::none)).batch);
    const uint64_t bound = held * 64 + (uint64_t(64) << 10);
    // made = n + a x 8192 + b x 64 + c x 1
    const uint64_t rest = bound - n;
    const uint64_t a = rest / 8192, b = rest % 8192 / 64, c = rest % 64;
    ASSERT_LE(a + b + c + 1, n);
    auto at = read_back(dictionary_file(dict, items(a, b, c), office::arrow_compression::none));
    ASSERT_EQ(held_of(at.batch), held);
    auto made = at.column.to_json(0);
    ASSERT_TRUE(made) << made.error().message();
    uint64_t text = 0;
    for (size_t k = 0; k < made->size(); ++k) {
        text += (*made)[k].as_string().size();
    }
    EXPECT_EQ(text, bound);
    auto past = read_back(dictionary_file(dict, items(a, b, c + 1), office::arrow_compression::none));
    ASSERT_EQ(held_of(past.batch), held);
    auto refused = past.column.to_json(0);
    ASSERT_FALSE(refused);
    EXPECT_EQ(std::string(refused.error().message().as_string_view()), BytesAnswer);
}

namespace {
    // An Arrow IPC file of one column "c", list<utf8_view>, one row of n
    // views, each a view of the same long string in one variadic buffer
    // (Arrow columnar format, "Variable-size Binary View Layout", from
    // memory: 16 bytes a view, its length, a 4-byte prefix, the buffer's
    // index and the offset in it)
    std::string view_file(size_t length, size_t n, office::arrow_compression c = office::arrow_compression::zstd, size_t pad = 0) {
        office::arrow_field item;
        item.name = sgcl::string("item");
        item.type = office::arrow_type::utf8_view;
        office::arrow_field col;
        col.name = sgcl::string("c");
        col.type = office::arrow_type::list;
        col.children.push_back(item);
        sgcl::vector<office::arrow_field> schema;
        schema.push_back(col);
        if (pad) {
            schema.push_back(pad_field());
        }
        sgcl::tracked_ptr<detail::SchemaData> sd = sgcl::make_tracked<detail::SchemaData>();
        sd->fields = schema;
        sgcl::tracked_ptr<detail::BatchData> b = detail::ArrowAccess::new_batch();
        b->schema = sd;
        b->rows = 1;
        const std::string text(length, 'v');
        std::vector<uint8_t> views(n * 16);
        for (size_t k = 0; k < n; ++k) {
            uint8_t* v = views.data() + k * 16;
            int32_t len = int32_t(length), buffer = 0, offset = 0;
            std::memcpy(v, &len, 4);
            std::memcpy(v + 4, text.data(), 4);
            std::memcpy(v + 8, &buffer, 4);
            std::memcpy(v + 12, &offset, 4);
        }
        int32_t offsets[2] = {0, int32_t(n)};
        detail::ArrowNode list;
        list.field = &sd->fields[0];
        list.length = 1;
        list.b1 = detail::arrow_keep(*b, raw_bytes(offsets, sizeof offsets));
        list.children.push_back(1);
        detail::ArrowNode values;
        values.field = &sd->fields[0].children[0];
        values.length = n;
        values.b1 = detail::arrow_keep(*b, raw_bytes(views.data(), views.size()));
        values.variadic.push_back(detail::arrow_keep(*b, raw_bytes(text.data(), text.size())));
        b->nodes.push_back(list);
        b->nodes.push_back(values);
        b->roots.push_back(0);
        if (pad) {
            add_pad(*b, sd->fields[1], pad);
        }
        return written(schema, b, c);
    }

    // An Arrow IPC file of one column "c", list<null>, one row of `items`
    // nulls (the null child takes no byte: Null Layout), and with `pad` or
    // `pad_value`, the column "pad" beside it
    std::string nulls_file(uint64_t items, office::arrow_compression c, size_t pad = 0, const std::string& pad_value = {}) {
        office::arrow_field item;
        item.name = sgcl::string("item");
        item.type = office::arrow_type::null;
        office::arrow_field col;
        col.name = sgcl::string("c");
        col.type = office::arrow_type::list;
        col.children.push_back(item);
        sgcl::vector<office::arrow_field> schema;
        schema.push_back(col);
        const bool padded = pad || !pad_value.empty();
        if (padded) {
            schema.push_back(pad_field());
        }
        sgcl::tracked_ptr<detail::SchemaData> sd = sgcl::make_tracked<detail::SchemaData>();
        sd->fields = schema;
        sgcl::tracked_ptr<detail::BatchData> b = detail::ArrowAccess::new_batch();
        b->schema = sd;
        b->rows = 1;
        int32_t offsets[2] = {0, int32_t(items)};
        detail::ArrowNode list;
        list.field = &sd->fields[0];
        list.length = 1;
        list.b1 = detail::arrow_keep(*b, raw_bytes(offsets, sizeof offsets));
        list.children.push_back(1);
        detail::ArrowNode nulls;
        nulls.field = &sd->fields[0].children[0];
        nulls.length = items;
        nulls.nulls = items;
        b->nodes.push_back(list);
        b->nodes.push_back(nulls);
        b->roots.push_back(0);
        if (padded) {
            add_pad(*b, sd->fields[1], pad, pad_value);
        }
        return written(schema, b, c);
    }

    const std::string PartsAnswer = "batch: to_json: a value past 64 parts a byte its batch holds";
}

// The same class through utf8_view (the review read it from the code, not
// probed): views into one variadic buffer, each made a string of its own.
// 400 views of one string of 1 MiB: refused as the dictionary's references;
// 40 made where the file holds the string uncompressed
TEST(OfficeModuleReviewJson, ViewsOfOneLongStringAreBounded) {
    const std::string file = view_file(size_t(1) << 20, 400);
    EXPECT_LT(file.size(), 16384u);
    auto r = read_back(file);
    auto j = r.column.to_json(0);
    ASSERT_FALSE(j);
    EXPECT_EQ(std::string(j.error().message().as_string_view()), BytesAnswer);
    auto within = read_back(view_file(size_t(1) << 20, 40, office::arrow_compression::none)).column.to_json(0);
    ASSERT_TRUE(within) << within.error().message();
    EXPECT_EQ(within->size(), 40u);
}

// The control: a dense text column read whole by the library's own writer's
// files — every row's value, and one row holding a list of every text of
// the batch (its text about the bytes the batch holds) — reads as before
TEST(OfficeModuleReviewJson, ADenseTextColumnStillReads) {
    struct Rec {
        sgcl::string name;
        sgcl::vector<sgcl::string> names;

        void describe(sgcl::field_list& f) {
            f.add("name", name);
            f.add("names", names);
        }
    };
    sgcl::vector<Rec> rows;
    sgcl::vector<sgcl::string> all;
    for (int i = 0; i < 2000; ++i) {
        all.push_back(sgcl::string("text " + std::to_string(i) + std::string(size_t(i % 97), 'q')));
    }
    for (int i = 0; i < 2000; ++i) {
        Rec r;
        r.name = all[size_t(i)];
        if (i == 0) {
            r.names = all;
        }
        rows.push_back(std::move(r));
    }
    auto batch = office::record_batch::of(rows);
    ASSERT_TRUE(batch);
    sgcl::io::buffer out;
    {
        auto w = office::arrow_writer::create(sgcl::io::writer(out), batch->schema());
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->write(*batch));
        ASSERT_TRUE(w->close());
    }
    auto o = out.data();
    auto r = read_back(std::string(reinterpret_cast<const char*>(o.data()), o.size()));
    auto names = r.batch.column(1);
    ASSERT_TRUE(names);
    auto list = names->to_json(0);
    ASSERT_TRUE(list) << list.error().message();
    EXPECT_EQ(list->size(), 2000u);
    for (uint64_t i = 0; i < r.batch.rows(); ++i) {
        auto v = r.column.to_json(i);
        ASSERT_TRUE(v) << i;
        EXPECT_EQ(std::string(v->as_string().as_string_view()), std::string(all[i].as_string_view()));
    }
}

// ---- Re-review D1: a column of compressible padding the value never reads
// raised both bounds, which took what the whole batch decompressed to (the
// reader's max_ratio 2^15): 300 references to a string of 1 MiB beside 30 MiB
// of zeros, 2258 bytes of file, made 300 MiB of text (346.7 MB peak); a list
// of 2 000 000 nulls beside 1 MiB of zeros, 842 bytes, made at 535.6 MB. Now
// a batch read from a file holds its message as stored and what
// decompression added, at most 16 times that: the zeros add at most 16
// times their few stored bytes
TEST(OfficeModuleReviewJson, ReferencesBesideAPaddingColumnAreBounded) {
    const std::string file = dictionary_file({std::string(size_t(1) << 20, 'x')}, std::vector<int8_t>(300, 0), office::arrow_compression::zstd, size_t(30) << 20);
    EXPECT_LT(file.size(), 16384u);
    auto r = read_back(file);
    EXPECT_LE(held_of(r.batch), 17 * file.size());
    auto j = r.column.to_json(0);
    ASSERT_FALSE(j);
    EXPECT_EQ(j.error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(std::string(j.error().message().as_string_view()), BytesAnswer);
}

TEST(OfficeModuleReviewJson, NullsBesideAPaddingColumnAreBounded) {
    const std::string file = nulls_file(2000000, office::arrow_compression::zstd, size_t(1) << 20);
    EXPECT_LT(file.size(), 4096u);
    auto r = read_back(file);
    EXPECT_LE(held_of(r.batch), 17 * file.size());
    auto j = r.column.to_json(0);
    ASSERT_FALSE(j);
    EXPECT_EQ(j.error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(std::string(j.error().message().as_string_view()), PartsAnswer);
}

// The views shape beside the padding (the re-review did not probe it: the same held)
TEST(OfficeModuleReviewJson, ViewsBesideAPaddingColumnAreBounded) {
    const std::string file = view_file(size_t(1) << 20, 300, office::arrow_compression::zstd, size_t(30) << 20);
    EXPECT_LT(file.size(), 16384u);
    auto r = read_back(file);
    EXPECT_LE(held_of(r.batch), 17 * file.size());
    auto j = r.column.to_json(0);
    ASSERT_FALSE(j);
    EXPECT_EQ(std::string(j.error().message().as_string_view()), BytesAnswer);
}

// The held at its edges: detail::arrow_held(stored, grown) is stored + grown
// up to grown = 16 x stored, then 17 x stored; saturated where 17 x stored
// would wrap
TEST(OfficeModuleReviewJson, TheHeldAtItsEdges) {
    using sgcl::office::detail::arrow_held;
    EXPECT_EQ(arrow_held(0, 0), 0u);
    EXPECT_EQ(arrow_held(0, 1000), 0u);   // nothing stored holds nothing
    EXPECT_EQ(arrow_held(100, 0), 100u);
    EXPECT_EQ(arrow_held(100, 1599), 1699u);
    EXPECT_EQ(arrow_held(100, 1600), 1700u);
    EXPECT_EQ(arrow_held(100, 1601), 1700u);
    EXPECT_EQ(arrow_held(100, UINT64_MAX), 1700u);
    EXPECT_EQ(arrow_held(UINT64_MAX / 17, UINT64_MAX), UINT64_MAX / 17 * 17);
    EXPECT_EQ(arrow_held(UINT64_MAX / 17 + 1, 0), UINT64_MAX);
}

// to_json at the parts' bound with the held on either side of 16 x stored: a
// list of k nulls beside a padding column, one row; the null items take no
// byte and the list's offsets (8 bytes) compress to the same size whatever
// k, so held is the same for k and k + 1 (asserted). Below: LZ4 over 4 KiB of
// ordinary text (grown under 16 x stored: held within 512 bytes of the same
// batch written without compression, the metadata and the buffers' padding
// apart). Above: Zstandard over 1 MiB of zeros (grown past 16 x stored: held
// exactly 17 x stored, a multiple of 17, at most 17 x the file). At the
// bound, held x 64 + 4096 parts (the list's and k nulls), made; one more
// refused
TEST(OfficeModuleReviewJson, ThePartsBoundAtTheHeldsEdges) {
    std::string text;
    for (int i = 0; text.size() < 4096; ++i) {
        text += "row " + std::to_string(i) + ": an ordinary line of text, ";
    }
    text.resize(4096);
    auto held_at = [](const std::string& file) {
        return held_of(read_back(file).batch);
    };
    struct Case {
        const char* name;
        office::arrow_compression c;
        size_t pad;
        std::string value;
    };
    const Case cases[] = {{"below", office::arrow_compression::lz4_frame, 0, text}, {"above", office::arrow_compression::zstd, size_t(1) << 20, {}}};
    for (const auto& k : cases) {
        SCOPED_TRACE(k.name);
        const std::string one = nulls_file(1, k.c, k.pad, k.value);
        const uint64_t held = held_at(one);
        if (k.pad) {
            EXPECT_EQ(held % 17, 0u);
            EXPECT_LE(held, 17 * one.size());
        } else {
            const uint64_t plain = held_at(nulls_file(1, office::arrow_compression::none, k.pad, k.value));
            EXPECT_LE(held, plain + 512);
            EXPECT_GE(held + 512, plain);
            EXPECT_LT(held, 17 * one.size());
        }
        const uint64_t most = held * 64 + 4096 - 1;
        auto at = read_back(nulls_file(most, k.c, k.pad, k.value));
        ASSERT_EQ(held_of(at.batch), held);
        auto made = at.column.to_json(0);
        ASSERT_TRUE(made) << made.error().message();
        EXPECT_EQ(made->size(), most);
        auto past = read_back(nulls_file(most + 1, k.c, k.pad, k.value));
        ASSERT_EQ(held_of(past.batch), held);
        auto refused = past.column.to_json(0);
        ASSERT_FALSE(refused);
        EXPECT_EQ(std::string(refused.error().message().as_string_view()), PartsAnswer);
    }
}

// What the library's own writer makes reads back under the default limits
// (DESIGN 1040), its three compressions: a table of ordinary text, 2000 rows
// of a number, a text and a list of three texts, the first row's list every
// text of the batch (the densest ordinary value: its text about what the
// batch holds); every value of every column made
TEST(OfficeModuleReviewJson, OurOwnFilesReadBackUnderTheBounds) {
    struct Rec {
        int64_t id = 0;
        sgcl::string name;
        sgcl::vector<sgcl::string> tags;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("tags", tags);
        }
    };
    sgcl::vector<sgcl::string> all;
    for (int i = 0; i < 2000; ++i) {
        all.push_back(sgcl::string("customer " + std::to_string(i * 7919 % 10007) + ", " + std::string(size_t(i % 61), "abcdefghij"[i % 10])));
    }
    sgcl::vector<Rec> rows;
    for (int i = 0; i < 2000; ++i) {
        Rec r;
        r.id = i;
        r.name = all[size_t(i)];
        if (i == 0) {
            r.tags = all;
        } else {
            r.tags = {sgcl::string("red"), sgcl::string("tag " + std::to_string(i % 37)), all[size_t(i * 13 % 2000)]};
        }
        rows.push_back(std::move(r));
    }
    auto batch = office::record_batch::of(rows);
    ASSERT_TRUE(batch);
    for (auto c : {office::arrow_compression::none, office::arrow_compression::lz4_frame, office::arrow_compression::zstd}) {
        SCOPED_TRACE(int(c));
        sgcl::io::buffer out;
        {
            auto w = office::arrow_writer::create(sgcl::io::writer(out), batch->schema(), {.compression = c});
            ASSERT_TRUE(w);
            ASSERT_TRUE(w->write(*batch));
            ASSERT_TRUE(w->close());
        }
        auto o = out.data();
        auto r = office::arrow_reader::from_bytes(bytes(std::string(reinterpret_cast<const char*>(o.data()), o.size())));
        ASSERT_TRUE(r);
        auto b = r->batch(0);
        ASSERT_TRUE(b);
        for (size_t col = 0; col < b->column_count(); ++col) {
            auto column = b->column(col);
            ASSERT_TRUE(column);
            for (uint64_t i = 0; i < b->rows(); ++i) {
                auto v = column->to_json(i);
                ASSERT_TRUE(v) << col << " " << i << ": " << v.error().message();
            }
        }
        auto list = b->column(2)->to_json(0);
        ASSERT_TRUE(list);
        EXPECT_EQ(list->size(), 2000u);
    }
}

namespace {
    // A file of n x 16 references to one string of 4 KiB (no compression:
    // the file's bytes about the batch's, 16 a unit for the indices)
    struct References {
        Read operator()(size_t n) const {
            return read_back(dictionary_file({std::string(4096, 'x')}, std::vector<int8_t>(n * 16, 0), office::arrow_compression::none));
        }
    };
}

// Memory per unit (16 references, 16 bytes of the file), measured in Debug
// (managed): to_json is refused past 64 bytes of text a byte held, having
// made at most that, 64 x 16 = 1 KiB of text a unit and the parts holding it
// (bound 4 KiB a unit; measured 3144 B, each 4 KiB string in a managed block
// of the next size class); before the fix every reference copied the 4 KiB
// string: 74 752 B a unit, measured on a5e5817f2
TEST(OfficeModuleReviewMemory, ToJsonOfReferencesByTheBytesHeld) {
    auto to_json = [](const Read& r) {
        auto j = r.column.to_json(0);
        return !j && j.error().why() == office::error::reason::limit_exceeded;
    };
    EXPECT_TRUE(to_json(References{}(64)));   // the path measured: refused
    const auto m = memory_linearity::measure(References{}, to_json, memory_linearity::Options{.n = 64, .peak_per_unit = 4096, .allocated_per_unit = 8192, .repeats = 2});
    if (m.skipped) {
        GTEST_SKIP() << m.reason;
    }
    std::printf("to_json of 16 references a unit: %s", m.describe().c_str());
    EXPECT_TRUE(m.ok) << m.describe();
}

namespace {
    // A file of 20 000 references to one string of 4 KiB (80 MiB of text
    // asked) beside a padding column of n x 16 KiB zeros, Zstandard: the file
    // grows by at most a few bytes a unit (Zstandard's run of zeros; 0.00
    // measured between 16 and 64 units, the body's 64-byte alignment taking
    // them), the bytes the batch decompresses to by 16 KiB a unit
    struct PaddedReferences {
        Read operator()(size_t n) const {
            return read_back(dictionary_file({std::string(4096, 'x')}, std::vector<int8_t>(20000, 0), office::arrow_compression::zstd, n * (size_t(16) << 10)));
        }
    };
}

// Memory per byte of the file (re-review D1), measured in Debug (managed):
// to_json is refused past 64 bytes of text a byte held, and a batch holds at
// most 17 times the bytes it takes in the file, so the text made before the
// refusal grows at most 64 x 17 bytes a byte of file; with the json's strings
// in blocks of the next size class and their parts, 4 x that. The bound a
// unit is that times the file's bytes a unit (measured here), 1 KiB at least
// (the meter's resolution); measured 0 B a unit. Before the fix the bound took
// the 16 KiB of zeros a unit, 64 x 16 KiB = 1 MiB of text: 1 148 245 B a unit
// measured on eeeb58306
TEST(OfficeModuleReviewMemory, ToJsonByTheFilesBytes) {
    auto file_size = [](size_t n) {
        return double(dictionary_file({std::string(4096, 'x')}, std::vector<int8_t>(20000, 0), office::arrow_compression::zstd, n * (size_t(16) << 10)).size());
    };
    const double per_unit = (file_size(64) - file_size(16)) / 48;
    const double bound = std::max(1024.0, per_unit * 64 * 17 * 4);
    std::printf("file bytes a unit %.2f, bound %.0f B a unit\n", per_unit, bound);
    auto to_json = [](const Read& r) {
        auto j = r.column.to_json(0);
        return !j && j.error().why() == office::error::reason::limit_exceeded;
    };
    EXPECT_TRUE(to_json(PaddedReferences{}(16)));   // the path measured: refused
    const auto m = memory_linearity::measure(PaddedReferences{}, to_json, memory_linearity::Options{.n = 16, .peak_per_unit = bound, .allocated_per_unit = 2 * bound, .repeats = 2});
    if (m.skipped) {
        GTEST_SKIP() << m.reason;
    }
    std::printf("to_json of references beside 16 KiB of zeros a unit: %s", m.describe().c_str());
    EXPECT_TRUE(m.ok) << m.describe();
}
