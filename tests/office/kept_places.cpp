//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The places a walk of office keeps inside the program's value while the
// program's own code runs (package 1520, DESIGN 1502, 1514): record_batch::of
// over a range of the program's records, the sheets' rows of a record
// (workbook_writer::write_rows), and record_batch::rows_as filling records.
// The program's code — a getter, a value form, a text type's to_text, a
// per-object describe, a setter, a from_text — changes the value being
// walked: grows the range or a container one of whose elements is open,
// erases in front of the open element, erases a map's other entries, resets
// an optional or a pointer, and collects. Every object of the test carries a
// word its destructor overwrites; every getter, setter and to_text checks
// the object it is given, and a destroyed one is counted (dead): the walk
// throws std::logic_error where its open element moved (DESIGN 1514) or
// writes what the pages say, and reads no destroyed object.
#include <tests/office/common.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/encoding/json.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <functional>
#include <list>
#include <ranges>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace office = sgcl::office;

namespace {
    // Which program code fires
    enum class code : uint8_t { getter, value_form, text_form, describe, setter, own_bytes, container };

    constexpr uint64_t Live = 0x6b6570746c697665ull;
    constexpr uint64_t Dead = 0x6b65707464656164ull;

    // One case's state, plain data of the test's own: what fires, at which
    // object (its id), what it changes (ctx, a raw place the case keeps)
    struct state_t {
        code kind = code::getter;
        int64_t target = -1;
        bool fired = false;
        int dead = 0;
        int killed = 0;   // objects destroyed by the change and its collections
        void (*act)() = nullptr;
        void* ctx = nullptr;
        // an object the case's change let go of while the walk still fills it: checked, as a raw address the
        // collector does not read, at each later program call of the walk (it must stay alive while filled)
        uintptr_t kept = 0;
    };
    state_t st;
    int destroyed = 0;

    void arm(code k, int64_t target, void (*act)(), void* ctx) {
        st = state_t{};
        st.kind = k;
        st.target = target;
        st.act = act;
        st.ctx = ctx;
    }

    // An object whose destruction leaves a word other than Live
    struct watched {
        uint64_t magic = Live;

        watched() = default;
        watched(const watched&) = default;
        watched& operator=(const watched&) = default;
        ~watched() {
            *reinterpret_cast<volatile uint64_t*>(&magic) = Dead;
            ++destroyed;
        }
    };

    void seen(const watched& w) {
        if (*reinterpret_cast<const volatile uint64_t*>(&w.magic) != Live) {
            ++st.dead;
        }
    }

    void seen_kept() {
        if (st.kept) {
            seen(*reinterpret_cast<const watched*>(st.kept));
        }
    }

    // The program's code at the target: the case's change, then two full
    // collections
    void fire(code k, int64_t id) {
        if (k != st.kind || id != st.target || !st.act || st.fired) {
            return;
        }
        st.fired = true;
        int before = destroyed;
        st.act();
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        st.killed = destroyed - before;
    }

    // A text type (its to_text and from_text the program's code), checked
    // too; its to_text reads nothing of itself after its code ran
    struct label : watched {
        int64_t id = 0;

        sgcl::string to_text() const {
            seen(*this);
            sgcl::string text(std::to_string(id));
            fire(code::text_form, id);
            return text;
        }

        static sgcl::optional<label> from_text(const sgcl::string& s) {
            label l;
            l.id = std::stoll(std::string(s.as_string_view()));
            if (l.id / 1000 == st.target / 1000) {
                seen_kept();   // a later element of the row whose object the change let go of
            }
            fire(code::text_form, l.id);
            return l;
        }
    };

    // A value written by its view's value form (the sheets' cells)
    struct stamp : watched {
        int64_t id = 0;
    };

    sgcl::mapper_view<stamp> stamp_view() {
        return sgcl::mapper_view<stamp>([](const stamp& s) {
            seen(s);
            int64_t id = s.id;
            fire(code::value_form, id);
            return id;
        });
    }

    // A record: through its describe (a container's elements: record_batch
    // passes no entry's view into them), or through a view of getters
    struct item : watched {
        int64_t id = 0;
        label lb;
        int64_t tail = 0;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("lb", lb);
            f.add("tail", tail);
        }
    };

    sgcl::mapper_view<item> item_view() {
        return sgcl::mapper_view<item>({
            {"id", [](const item& x) {
                 seen(x);
                 int64_t id = x.id;
                 fire(code::getter, id);
                 return id;
             }},
            {"lb", &item::lb},
            {"tail", [](const item& x) {
                 seen(x);
                 return x.tail;
             }},
        });
    }

    item make_item(int64_t id) {
        item i;
        i.id = id;
        i.lb.id = id;
        i.tail = id + 7;
        return i;
    }

    std::string key_of(int k) {
        char key[8];
        std::snprintf(key, sizeof(key), "k%02d", k);
        return key;
    }

    struct outcome {
        bool fired = false;
        bool threw = false;   // std::logic_error
        bool ok = false;
        int dead = 0;
        int killed = 0;
        std::string what;
    };

    std::string text_of(const outcome& o) {
        return std::string("fired ") + (o.fired ? "1" : "0") + " threw " + (o.threw ? "1" : "0") + " ok " + (o.ok ? "1" : "0") + " dead " +
               std::to_string(o.dead) + " killed " + std::to_string(o.killed) + (o.what.empty() ? "" : " (" + o.what + ")");
    }

    void take_state(outcome& o) {
        o.fired = st.fired;
        o.dead = st.dead;
        o.killed = st.killed;
        st = state_t{};
    }

    // ---- record_batch::of ----

    struct arow : watched {
        int64_t id = 0;
        sgcl::vector<item> items;
        sgcl::optional<item> opt;
        sgcl::sorted_map<sgcl::string, item> attrs;
        label lb;
        int64_t tail = 0;
    };

    // Row r's id is 1000 (r + 1); its items' ids are the row's + 10 + k, its
    // optional's + 50, its map's values' + 100 + k (keys k00 to k19)
    sgcl::vector<arow> arows(int n) {
        sgcl::vector<arow> v;
        for (int r = 0; r < n; ++r) {
            arow a;
            a.id = 1000 * (r + 1);
            for (int k = 0; k < 3; ++k) {
                a.items.push_back(make_item(a.id + 10 + k));
            }
            a.opt = make_item(a.id + 50);
            for (int k = 0; k < 20; ++k) {
                a.attrs.insert_or_assign(sgcl::string(key_of(k)), make_item(a.id + 100 + k));
            }
            a.lb.id = a.id + 5;
            a.tail = a.id + 7;
            v.push_back(a);
        }
        return v;
    }

    sgcl::mapper_view<arow> arow_view() {
        return sgcl::mapper_view<arow>({
            {"id", [](const arow& x) {
                 seen(x);
                 int64_t id = x.id;
                 fire(code::getter, id);
                 return id;
             }},
            {"items", &arow::items},
            {"opt", &arow::opt, item_view()},
            {"attrs", &arow::attrs},
            {"lb", &arow::lb},
            {"tail", [](const arow& x) {
                 seen(x);
                 int64_t tail = x.tail;
                 fire(code::getter, tail);
                 return tail;
             }},
        });
    }

    sgcl::vector<arow>& arows_of() {
        return *static_cast<sgcl::vector<arow>*>(st.ctx);
    }

    // ---- workbook_writer::write_rows ----

    struct srow : watched {
        int64_t id = 0;
        stamp sp;
        label lb;
        sgcl::optional<stamp> osp;
        sgcl::optional<label> olb;
        sgcl::tracked_ptr<stamp> psp;
        sgcl::tracked_ptr<label> plb;
        int64_t tail = 0;
    };

    // Row r's id is 1000 (r + 1); its stamp's + 1, its label's + 2, its
    // optionals' + 3 and + 4, its pointers' objects' + 5 and + 6
    sgcl::vector<srow> srows(int n) {
        sgcl::vector<srow> v;
        for (int r = 0; r < n; ++r) {
            srow s;
            s.id = 1000 * (r + 1);
            s.sp.id = s.id + 1;
            s.lb.id = s.id + 2;
            s.osp.emplace().id = s.id + 3;
            s.olb.emplace().id = s.id + 4;
            s.psp = sgcl::make_tracked<stamp>();
            s.psp->id = s.id + 5;
            s.plb = sgcl::make_tracked<label>();
            s.plb->id = s.id + 6;
            s.tail = s.id + 7;
            v.push_back(s);
        }
        return v;
    }

    sgcl::mapper_view<srow> srow_view() {
        auto sv = stamp_view();
        return sgcl::mapper_view<srow>({
            {"id", [](const srow& x) {
                 seen(x);
                 int64_t id = x.id;
                 fire(code::getter, id);
                 return id;
             }},
            {"sp", &srow::sp, sv},
            {"lb", &srow::lb},
            {"osp", &srow::osp, sv},
            {"olb", &srow::olb},
            {"psp", &srow::psp, sv},
            {"plb", &srow::plb},
            {"tail", [](const srow& x) {
                 seen(x);
                 int64_t tail = x.tail;
                 fire(code::getter, tail);
                 return tail;
             }},
        });
    }

    sgcl::vector<srow>& srows_of() {
        return *static_cast<sgcl::vector<srow>*>(st.ctx);
    }

    // The cells of the second data row, as text (an empty cell "")
    std::vector<std::string> second_row(const sgcl::io::buffer& book) {
        std::vector<std::string> out;
        auto w = office::workbook::from_bytes(book.data());
        if (!w) {
            return out;
        }
        int i = 0;
        for (auto& r : w->sheet_at(0)->rows()) {
            if (i++ == 2 && r) {
                for (const auto& c : *r) {
                    out.push_back(c.type() == office::cell::kind::empty ? std::string() : std::string(c.to_string().as_string_view()));
                }
            }
        }
        return out;
    }

    // ---- the product ----

    enum class entry_kind : uint8_t { of, write_rows };
    enum class holder : uint8_t { root, vector_grown, vector_erased_in_front, optional_reset, pointer_reset, map_erased };
    enum class expect : uint8_t { throws, writes, none };

    const char* name_of(entry_kind e) {
        return e == entry_kind::of ? "record_batch::of" : "write_rows";
    }

    const char* name_of(holder h) {
        switch (h) {
            case holder::root: return "the root range grown";
            case holder::vector_grown: return "a vector grown";
            case holder::vector_erased_in_front: return "a vector's element erased in front";
            case holder::optional_reset: return "an optional reset";
            case holder::pointer_reset: return "a pointer reset";
            case holder::map_erased: return "a map's other entries erased";
        }
        return "";
    }

    const char* name_of(code k) {
        switch (k) {
            case code::getter: return "a getter";
            case code::value_form: return "a value form";
            case code::text_form: return "a text form";
            case code::describe: return "a describe";
            case code::setter: return "a setter";
        }
        return "";
    }

    // A cell of the product: the program's code (kind) at the object of id
    // target makes the change (act); a cell no form of the entry reaches
    // says why (none)
    struct cell_case {
        entry_kind e;
        holder h;
        code k;
        expect x;
        int64_t target = 0;
        void (*act)() = nullptr;
        const char* why = "";
        // what a written cell checks of the batch or the workbook
        std::function<void(const office::record_batch&)> batch_check;
        std::function<void(const std::vector<std::string>&)> sheet_check;
    };

    void grow_arows() {
        auto& v = arows_of();
        v.resize(v.size() + 4096);
    }

    void erase_other_attrs(int kept) {
        auto& m = arows_of()[1].attrs;
        for (int k = 0; k < 20; ++k) {
            if (k != kept) {
                m.erase(sgcl::string(key_of(k)));
            }
        }
    }

    // The second row's entry of a column as JSON text
    std::string json_at(const office::record_batch& b, const char* column) {
        auto c = b.column(sgcl::string_view(column));
        if (!c) {
            return "no column";
        }
        auto j = c->to_json(1);
        return j ? std::string(j->to_string().as_string_view()) : std::string("no json");
    }

    // The keys of a map's JSON object in the order written
    std::vector<std::string> keys_in(const std::string& json) {
        std::vector<std::string> keys;
        for (size_t at = json.find("\"k"); at != std::string::npos; at = json.find("\"k", at + 1)) {
            keys.push_back(json.substr(at + 1, 3));
        }
        return keys;
    }

    std::vector<cell_case> product() {
        std::vector<cell_case> cases;
        const code kinds[] = {code::getter, code::value_form, code::text_form};
        const holder holders[] = {holder::root, holder::vector_grown, holder::vector_erased_in_front, holder::optional_reset, holder::pointer_reset, holder::map_erased};
        for (entry_kind e : {entry_kind::of, entry_kind::write_rows}) {
            for (holder h : holders) {
                for (code k : kinds) {
                    cell_case c{e, h, k, expect::none};
                    if (e == entry_kind::of) {
                        if (k == code::value_form) {
                            c.why = "record_batch::of writes a record as a struct of its entries, never through a value form";
                        } else if (h == holder::pointer_reset) {
                            c.why = "record_batch::of refuses a pointer (type_mismatch) before it walks a value (RecordBatchOfRefusesAPointer)";
                        } else if (h == holder::root) {
                            // a row's getter, or an element's to_text, grows the range of rows
                            c.x = expect::throws;
                            c.target = k == code::getter ? 2000 : 2010;
                            c.act = &grow_arows;
                        } else if (h == holder::vector_grown || h == holder::vector_erased_in_front) {
                            const bool grown = h == holder::vector_grown;
                            if (k == code::getter) {
                                // the row's getter changes its vector ahead of the walk: it is walked as it is then
                                c.x = expect::writes;
                                c.target = 2000;
                                c.act = grown ? +[] { arows_of()[1].items.resize(4096); } : +[] { arows_of()[1].items.erase(arows_of()[1].items.begin()); };
                                c.batch_check = [grown](const office::record_batch& b) {
                                    auto c2 = b.column(sgcl::string_view("items"));
                                    ASSERT_TRUE(c2);
                                    auto j = c2->to_json(1);
                                    ASSERT_TRUE(j);
                                    EXPECT_EQ(j->size(), grown ? 4096u : 2u);
                                    EXPECT_EQ((*j)[size_t(0)]["id"].as_int(0), grown ? 2010 : 2011);
                                };
                            } else {
                                // an element's to_text changes the vector it lies in
                                c.x = expect::throws;
                                c.target = grown ? 2010 : 2011;
                                c.act = grown ? +[] { arows_of()[1].items.resize(4096); } : +[] { arows_of()[1].items.erase(arows_of()[1].items.begin()); };
                            }
                        } else if (h == holder::optional_reset) {
                            // the optional's value's getter, or its label's to_text, empties it
                            c.x = expect::throws;
                            c.target = 2050;
                            c.act = +[] { arows_of()[1].opt.reset(); };
                        } else if (h == holder::map_erased) {
                            c.x = expect::writes;
                            if (k == code::getter) {
                                // the row's getter erases the map's entries but k05 ahead of the walk
                                c.target = 2000;
                                c.act = +[] { erase_other_attrs(5); };
                                c.batch_check = [](const office::record_batch& b) {
                                    EXPECT_EQ(keys_in(json_at(b, "attrs")), std::vector<std::string>{"k05"});
                                };
                            } else {
                                // k05's label erases the other entries: k00 to k04 were written, k06 to k19
                                // are passed over
                                c.target = 2105;
                                c.act = +[] { erase_other_attrs(5); };
                                c.batch_check = [](const office::record_batch& b) {
                                    EXPECT_EQ(keys_in(json_at(b, "attrs")), (std::vector<std::string>{"k00", "k01", "k02", "k03", "k04", "k05"}));
                                };
                            }
                        }
                    } else {
                        if (h == holder::vector_grown || h == holder::vector_erased_in_front || h == holder::map_erased) {
                            c.why = "write_rows writes no container (a container has no cell: type_mismatch)";
                        } else if (h == holder::root) {
                            // the row's getter, its stamp's value form or its label's to_text grows the rows
                            c.x = expect::throws;
                            c.target = k == code::getter ? 2000 : k == code::value_form ? 2001 : 2002;
                            c.act = +[] {
                                auto& v = srows_of();
                                v.resize(v.size() + 4096);
                            };
                        } else {
                            // cells: id sp lb osp olb psp plb tail
                            const bool opt = h == holder::optional_reset;
                            c.x = expect::writes;
                            if (k == code::getter) {
                                // the row's getter empties a later entry's holder: an empty cell
                                c.target = 2000;
                                c.act = opt ? +[] { srows_of()[1].osp.reset(); srows_of()[1].olb.reset(); }
                                            : +[] { srows_of()[1].psp.reset(); srows_of()[1].plb.reset(); };
                                c.sheet_check = [opt](const std::vector<std::string>& cells) {
                                    ASSERT_EQ(cells.size(), 8u);
                                    EXPECT_EQ(cells[3], opt ? "" : "2003");
                                    EXPECT_EQ(cells[4], opt ? "" : "2004");
                                    EXPECT_EQ(cells[5], opt ? "2005" : "");
                                    EXPECT_EQ(cells[6], opt ? "2006" : "");
                                    EXPECT_EQ(cells[7], "2007");
                                };
                            } else {
                                // the value's own value form or to_text empties its holder: its cell is the value
                                // it gave, nothing of it is read after
                                const bool form = k == code::value_form;
                                c.target = opt ? (form ? 2003 : 2004) : (form ? 2005 : 2006);
                                if (opt) {
                                    c.act = form ? +[] { srows_of()[1].osp.reset(); } : +[] { srows_of()[1].olb.reset(); };
                                } else {
                                    c.act = form ? +[] { srows_of()[1].psp.reset(); } : +[] { srows_of()[1].plb.reset(); };
                                }
                                c.sheet_check = [](const std::vector<std::string>& cells) {
                                    ASSERT_EQ(cells.size(), 8u);
                                    EXPECT_EQ(cells[3], "2003");
                                    EXPECT_EQ(cells[4], "2004");
                                    EXPECT_EQ(cells[5], "2005");
                                    EXPECT_EQ(cells[6], "2006");
                                    EXPECT_EQ(cells[7], "2007");
                                };
                            }
                        }
                    }
                    cases.push_back(std::move(c));
                }
            }
        }
        return cases;
    }

    outcome run(const cell_case& c) {
        outcome o;
        if (c.e == entry_kind::of) {
            sgcl::vector<arow> rows = arows(4);
            auto view = arow_view();
            arm(c.k, c.target, c.act, &rows);
            try {
                auto b = office::record_batch::of(rows, view);
                o.ok = bool(b);
                if (!b) {
                    o.what = std::string(b.error().message().as_string_view());
                }
                take_state(o);
                if (b && c.batch_check) {
                    c.batch_check(*b);
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
                take_state(o);
            }
        } else {
            sgcl::vector<srow> rows = srows(4);
            auto view = srow_view();
            sgcl::io::buffer out;
            auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
            EXPECT_TRUE(w);
            EXPECT_TRUE(w->add_sheet(sgcl::string("S")));
            arm(c.k, c.target, c.act, &rows);
            try {
                auto r = w->write_rows(rows, view);
                o.ok = bool(r);
                if (!r) {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            take_state(o);
            EXPECT_TRUE(w->close());
            if (o.ok && c.sheet_check) {
                c.sheet_check(second_row(out));
            }
        }
        return o;
    }
}

// The product: each entry × what the program's code changes × the kind of
// the program's code, its size asserted; a cell no form of the entry reaches
// is listed with the reason. On the old code the throwing cells read
// destroyed objects (dead) and wrote on, and the map's cells read the
// erased entries' values through the places core's sorted iteration gathered
TEST(OfficeKeptPlaces, TheProductOfEntriesChangesAndCode) {
    auto cases = product();
    ASSERT_EQ(cases.size(), 2u * 6u * 3u);
    size_t ran = 0, none = 0;
    for (const auto& c : cases) {
        std::string name = std::string(name_of(c.e)) + ", " + name_of(c.h) + " by " + name_of(c.k);
        if (c.x == expect::none) {
            ++none;
            std::printf("%s: none (%s)\n", name.c_str(), c.why);
            continue;
        }
        ++ran;
        outcome o = run(c);
        std::printf("%s: %s\n", name.c_str(), text_of(o).c_str());
        EXPECT_TRUE(o.fired) << name;
        EXPECT_EQ(o.dead, 0) << name << ": " << text_of(o);
        if (c.x == expect::throws) {
            EXPECT_TRUE(o.threw) << name << ": " << text_of(o);
        } else {
            EXPECT_TRUE(o.ok) << name << ": " << text_of(o);
        }
    }
    EXPECT_EQ(ran, 19u);
    EXPECT_EQ(none, 17u);
}

// The root range erased in front of the open row (its count and its data
// move), and grown by the walk's last act on its last row, nothing of it
// read after: thrown, whichever entry (on the old code the first read the
// rows after the erase from their old places)
TEST(OfficeKeptPlaces, TheRootRangeChangedAtItsLastRow) {
    {
        sgcl::vector<arow> rows = arows(4);
        auto view = arow_view();
        arm(code::getter, 3000, +[] { arows_of().erase(arows_of().begin()); }, &rows);
        outcome o;
        EXPECT_THROW((void)office::record_batch::of(rows, view), std::logic_error);
        take_state(o);
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0);
    }
    {
        sgcl::vector<arow> rows = arows(4);
        auto view = arow_view();
        arm(code::getter, 4007, +[] { arows_of().push_back(arow()); }, &rows);
        outcome o;
        EXPECT_THROW((void)office::record_batch::of(rows, view), std::logic_error);
        take_state(o);
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0);
    }
    {
        sgcl::vector<srow> rows = srows(4);
        auto view = srow_view();
        sgcl::io::buffer out;
        auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet(sgcl::string("S")));
        arm(code::getter, 4007, +[] { srows_of().push_back(srow()); }, &rows);
        outcome o;
        EXPECT_THROW((void)w->write_rows(rows, view), std::logic_error);
        take_state(o);
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0);
        EXPECT_TRUE(w->close());
    }
}

namespace {
    // A type described object by object (virtual functions): its describe
    // is the program's code on each object
    struct poly : watched {
        int64_t id = 0;
        label lb;

        virtual ~poly() = default;
        poly() = default;
        poly(const poly&) = default;
        poly& operator=(const poly&) = default;

        void describe(sgcl::field_list& f) {
            fire(code::describe, id);
            f.add("id", id);
            f.add("lb", lb);
        }
    };

    struct prow : watched {
        int64_t id = 0;
        sgcl::vector<poly> polys;
        label lb;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("polys", polys);
            f.add("lb", lb);
        }
    };
}

// A per-object describe that grows the range of rows or the vector its
// object lies in: the walk throws before it reads the object (on the old
// code the open vector's case read three destroyed objects)
TEST(OfficeKeptPlaces, RecordBatchOfAfterADescribeMovedTheObject) {
    sgcl::vector<prow> rows;
    for (int r = 0; r < 3; ++r) {
        prow p;
        p.id = 1000 * (r + 1);
        for (int k = 0; k < 3; ++k) {
            poly q;
            q.id = p.id + 10 + k;
            q.lb.id = q.id;
            p.polys.push_back(q);
        }
        p.lb.id = p.id + 5;
        rows.push_back(p);
    }
    for (int which = 0; which < 2; ++which) {
        arm(code::describe, 2010,
            which == 0 ? +[] { auto& v = *static_cast<sgcl::vector<prow>*>(st.ctx); v.resize(v.size() + 4096); }
                       : +[] { auto& v = *static_cast<sgcl::vector<prow>*>(st.ctx); v[1].polys.resize(4096); },
            &rows);
        outcome o;
        try {
            o.ok = bool(office::record_batch::of(rows));
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        take_state(o);
        std::printf("of: a describe grows %s: %s\n", which == 0 ? "the root range" : "the open vector", text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_TRUE(o.threw) << text_of(o);
        EXPECT_EQ(o.dead, 0) << text_of(o);
        rows.resize(3);
        rows[1].polys.resize(3);
    }
}

// record_batch::of refuses a pointer before it walks a value: the chain
// through a pointer in its walk is reached by no batch
TEST(OfficeKeptPlaces, RecordBatchOfRefusesAPointer) {
    struct with_pointer {
        int64_t id = 0;
        sgcl::tracked_ptr<item> p;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("p", p);
        }
    };
    sgcl::vector<with_pointer> rows(2);
    rows[0].p = sgcl::make_tracked<item>(make_item(5));
    auto b = office::record_batch::of(rows);
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().why(), office::error::reason::type_mismatch);
}

namespace {
    // ---- record_batch::rows_as: the program's setters ----

    struct sub : watched {
        int64_t a = 0;
        int64_t b = 0;
    };

    struct subw {
        int64_t a = 0;
        int64_t b = 0;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    sgcl::mapper<sub> sub_mapper() {
        return sgcl::mapper<sub>({
            {"a", [](sub& x, int64_t v) {
                 seen(x);
                 x.a = v;
                 fire(code::setter, v);
             }},
            {"b", [](sub& x, int64_t v) {
                 seen(x);
                 x.b = v;
             }},
        });
    }

    struct rp {
        int64_t mark = 0;
        sgcl::tracked_ptr<sub> p;
    };

    struct ro {
        int64_t mark = 0;
        sgcl::optional<sub> p;
    };

    struct wp {
        int64_t mark = 0;
        sgcl::optional<subw> p;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("p", p);
        }
    };

    sgcl::vector<wp> wps() {
        sgcl::vector<wp> rows;
        for (int r = 0; r < 3; ++r) {
            wp w;
            w.mark = r;
            w.p = subw{1000 * (r + 1) + 1, 1000 * (r + 1) + 2};
            rows.push_back(w);
        }
        return rows;
    }

    // a fixed array inside an object a pointer leads to, filled through
    // describe (rows_as passes no entry's mapper into a container's
    // elements): its program code is a label's from_text
    struct subd : watched {
        int64_t a = 0;
        label lb;
        int64_t b = 0;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("lb", lb);
            f.add("b", b);
        }
    };

    struct holder_obj : watched {
        std::array<subd, 2> arr;

        void describe(sgcl::field_list& f) {
            f.add("arr", arr);
        }
    };

    struct rf {
        int64_t mark = 0;
        sgcl::tracked_ptr<holder_obj> p;
    };

    struct wf {
        int64_t mark = 0;
        sgcl::optional<holder_obj> p;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("p", p);
        }
    };

    template<class T>
    outcome rows_as_run(const office::record_batch& b, const sgcl::mapper<T>& m) {
        outcome o;
        try {
            o.ok = true;
            for (auto& r : b.rows_as(m)) {
                if (!r) {
                    o.ok = false;
                    o.what = std::string(r.error().message().as_string_view());
                    break;
                }
            }
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        take_state(o);
        return o;
    }
}

// rows_as: a setter that empties the optional whose value it fills (on the
// old code the next setter was given the destroyed value: dead 1) ends the
// rows with std::logic_error; a setter that resets the last pointer to the
// object being filled, and a from_text that resets the pointer to the object
// holding a fixed array being filled, destroy nothing while it is filled
// (the walk's places lie on its frames, which the collector reads): the
// object is seen alive by the setters and from_texts after the change. The
// collections at the change may destroy an earlier row's objects, which the
// generator let go of: those are not counted against the walk
TEST(OfficeKeptPlaces, RowsAsAfterASetterLetGoOfItsValue) {
    auto b = office::record_batch::of(wps());
    ASSERT_TRUE(b) << b.error().message();
    {
        auto m = sgcl::mapper<ro>({
            {"mark", [](ro& x, int64_t v) {
                 st.ctx = &x;
                 x.mark = v;
             }},
            {"p", &ro::p, &ro::p, sub_mapper()},
        });
        arm(code::setter, 2001, +[] { static_cast<ro*>(st.ctx)->p.reset(); }, nullptr);
        outcome o = rows_as_run(*b, m);
        std::printf("rows_as: an optional reset by its value's setter: %s\n", text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_TRUE(o.threw) << text_of(o);
        EXPECT_EQ(o.dead, 0) << text_of(o);
    }
    {
        auto m = sgcl::mapper<rp>({
            {"mark", [](rp& x, int64_t v) {
                 st.ctx = &x;
                 x.mark = v;
             }},
            {"p", &rp::p, &rp::p, sub_mapper()},
        });
        arm(code::setter, 2001, +[] { static_cast<rp*>(st.ctx)->p.reset(); }, nullptr);
        outcome o = rows_as_run(*b, m);
        std::printf("rows_as: a pointer reset by its object's setter: %s\n", text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.dead, 0) << text_of(o);
    }
    {
        sgcl::vector<wf> rows;
        for (int r = 0; r < 3; ++r) {
            wf w;
            w.mark = r;
            holder_obj h;
            for (int k = 0; k < 2; ++k) {
                h.arr[size_t(k)].a = 1000 * (r + 1) + 10 * k + 1;
                h.arr[size_t(k)].lb.id = 1000 * (r + 1) + 10 * k + 2;
                h.arr[size_t(k)].b = 1000 * (r + 1) + 10 * k + 3;
            }
            w.p = h;
            rows.push_back(w);
        }
        auto fb = office::record_batch::of(rows);
        ASSERT_TRUE(fb) << fb.error().message();
        auto m = sgcl::mapper<rf>({
            {"mark", [](rf& x, int64_t v) {
                 st.ctx = &x;
                 x.mark = v;
             }},
            {"p", &rf::p, &rf::p},
        });
        arm(code::text_form, 2002, +[] {
            auto& r = *static_cast<rf*>(st.ctx);
            st.kept = reinterpret_cast<uintptr_t>(static_cast<const watched*>(r.p.get()));
            r.p.reset();
        }, nullptr);
        outcome o = rows_as_run(*fb, m);
        std::printf("rows_as: a fixed array's object reset by an element's from_text: %s\n", text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.dead, 0) << text_of(o);
    }
}

namespace {
    // ---- maps written in their own order, put in the order of their keys ----

    enum class color : uint8_t { red, green };

    // Every kind of column a map's value may hold, so that the rows moved
    // into the order of the keys carry each kind's buffers: validity, bits,
    // fixed widths, texts, lists, fixed-size lists, bytes, structs and a map
    // of their own
    template<template<class, class> class Map>
    struct val {
        sgcl::optional<int64_t> o;
        bool flag = false;
        sgcl::string s;
        sgcl::vector<int32_t> l;
        std::array<int16_t, 2> f{};
        sgcl::vector<std::byte> bytes;
        std::array<std::byte, 3> fixed{};
        sgcl::optional<subw> sw;
        Map<sgcl::string, int64_t> inner;
        double d = 0;

        void describe(sgcl::field_list& f2) {
            f2.add("o", o);
            f2.add("flag", flag);
            f2.add("s", s);
            f2.add("l", l);
            f2.add("f", f);
            f2.add("bytes", bytes);
            f2.add("fixed", fixed);
            f2.add("sw", sw);
            f2.add("inner", inner);
            f2.add("d", d);
        }
    };

    template<template<class, class> class Map>
    struct mrow {
        int64_t id = 0;
        Map<sgcl::string, val<Map>> m;   // keys "key 0" to "key 100": their text order is not their numbers'

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    template<template<class, class> class Map>
    sgcl::vector<mrow<Map>> mrows(int n, int entries) {
        sgcl::vector<mrow<Map>> rows;
        for (int r = 0; r < n; ++r) {
            mrow<Map> row;
            row.id = r;
            for (int k = 0; k < entries; ++k) {
                val<Map> v;
                if ((k + r) % 3) {
                    v.o = int64_t(k * 7 + r);
                }
                v.flag = (k + r) % 2;
                v.s = sgcl::string("text " + std::to_string(k * 31 + r));
                for (int i = 0; i < (k + r) % 4; ++i) {
                    v.l.push_back(int32_t(k * 100 + i));
                }
                v.f = {int16_t(k), int16_t(-k)};
                for (int i = 0; i < k % 5; ++i) {
                    v.bytes.push_back(std::byte(k + i));
                }
                v.fixed = {std::byte(k), std::byte(r), std::byte(k + r)};
                if (k % 2) {
                    v.sw = subw{k, r};
                }
                for (int i = 0; i < (k + r) % 6; ++i) {
                    v.inner.insert_or_assign(sgcl::string("i" + std::to_string((i * 7 + k) % 23)), int64_t(i * 1000 + k));
                }
                v.d = k * 0.25;
                row.m.insert_or_assign(sgcl::string("key " + std::to_string((k * 37 + r) % 101)), v);
            }
            rows.push_back(row);
        }
        return rows;
    }

    template<class K, class V>
    using hashed = sgcl::map<K, V>;
    template<class K, class V>
    using sorted = sgcl::sorted_map<K, V>;
    template<class K, class V>
    using descending = sgcl::sorted_map<K, V, std::greater<K>>;
}

// A hashed map and a map of the reverse order are
// written inside their own iteration and put in the order of their keys'
// texts after it: every column of every row equal to the same values in a
// sorted map of texts, whose order is that already (the oracle: no row moved
// there), and read back by rows_as into the sorted form, equal
TEST(OfficeKeptPlaces, MapsAreWrittenInTheOrderOfTheirKeysTexts) {
    for (int entries : {0, 1, 2, 17, 64}) {
        auto expect = office::record_batch::of(mrows<sorted>(5, entries));
        ASSERT_TRUE(expect) << expect.error().message();
        auto from_hashed = office::record_batch::of(mrows<hashed>(5, entries));
        ASSERT_TRUE(from_hashed) << from_hashed.error().message();
        auto from_descending = office::record_batch::of(mrows<descending>(5, entries));
        ASSERT_TRUE(from_descending) << from_descending.error().message();
        for (size_t c = 0; c < expect->column_count(); ++c) {
            auto e = expect->column(c);
            auto h = from_hashed->column(c);
            auto d = from_descending->column(c);
            ASSERT_TRUE(e && h && d);
            for (uint64_t r = 0; r < expect->rows(); ++r) {
                std::string want(e->to_json(r)->to_string().as_string_view());
                EXPECT_EQ(std::string(h->to_json(r)->to_string().as_string_view()), want) << "hashed, column " << c << " row " << r;
                EXPECT_EQ(std::string(d->to_json(r)->to_string().as_string_view()), want) << "descending, column " << c << " row " << r;
            }
        }
        // the keys in the order of their texts ("key 10" before "key 9")
        if (entries > 2) {
            std::string m(from_hashed->column(sgcl::string_view("m"))->to_json(0)->to_string().as_string_view());
            std::vector<std::string> keys;
            for (size_t at = m.find("\"key "); at != std::string::npos; at = m.find("\"key ", at + 1)) {
                keys.push_back(m.substr(at + 1, m.find('"', at + 1) - at - 1));
            }
            EXPECT_EQ(keys.size(), size_t(entries)) << m;
            EXPECT_TRUE(std::is_sorted(keys.begin(), keys.end())) << m;
        }
        size_t n = 0;
        auto back = mrows<sorted>(5, entries);
        for (auto& r : from_hashed->rows_as<mrow<sorted>>()) {
            ASSERT_TRUE(r) << r.error().message();
            ASSERT_LT(n, back.size());
            EXPECT_EQ(r->m.size(), back[n].m.size());
            for (const auto& [k, v] : back[n].m) {
                auto it = r->m.find(k);
                ASSERT_NE(it, r->m.end());
                EXPECT_EQ(it->second.s, v.s);
                EXPECT_EQ(it->second.o, v.o);
                EXPECT_EQ(it->second.l, v.l);
                EXPECT_EQ(it->second.inner, v.inner);
            }
            ++n;
        }
        EXPECT_EQ(n, 5u);
    }
}

namespace {
    // a text type that does nothing but give its text: its to_text is still
    // the program's code, so a container of records holding one is held
    struct qtext {
        int64_t n = 0;

        sgcl::string to_text() const {
            return sgcl::string(std::to_string(n));
        }

        static sgcl::optional<qtext> from_text(const sgcl::string& s) {
            return qtext{std::stoll(std::string(s.as_string_view()))};
        }
    };

    struct subq {
        int64_t a = 0;
        qtext b;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    template<class M>
    struct one_map_of {
        M m;

        void describe(sgcl::field_list& f) {
            f.add("m", m);
        }
    };

    template<class Row, class V>
    sgcl::vector<Row> one_row(size_t n) {
        sgcl::vector<Row> rows(1);
        for (size_t i = 0; i < n; ++i) {
            V v;
            v.a = int64_t(i);
            if constexpr (std::is_same_v<V, subq>) {
                v.b = qtext{int64_t(i % 1000)};
            } else {
                v.b = -int64_t(i);
            }
            rows[0].m.insert_or_assign(sgcl::string("k" + std::to_string(i * 7919 % 1000003)), v);
        }
        return rows;
    }

    template<class Row, class V>
    memory_linearity::Result measure_one_row(double peak, double allocated) {
        return memory_linearity::measure([](size_t n) { return one_row<Row, V>(n); },
                                         [](const sgcl::vector<Row>& rows) { return office::record_batch::of(rows).has_value(); },
                                         memory_linearity::Options{.n = 2000, .peak_per_unit = peak, .allocated_per_unit = allocated, .which = memory_linearity::memory::unmanaged});
    }
}

// What a map's walk keeps for the call (package 1559). An entry writes about
// 28 bytes to the columns (a key of 7 characters and its offset, two values
// of 8 bytes or a short text and its offset, the validity bits): 56 at the
// peak of their doubling buffers, so at most 64 a unit of peak and 128
// allocated (the doublings' sum), plus what the order costs:
//   - a sorted map of records of two numbers (they run none of the
//     program's code): in the order of their keys already, nothing more;
//   - a hashed one: core's key order by places, 24 bytes an entry (a view of
//     the key and the value's place) for the call: 88 and 152;
//   - a hashed map of records holding a text type (its to_text the
//     program's code): each entry's node held, 40 bytes an entry of order in
//     plain memory reserved at once (and a word an entry in managed memory,
//     not counted here) and its key's 7 characters copied, 14 at the peak of
//     their doubling buffer and 14 allocated in the doublings' sum (package
//     1559, fix round 1): 64 + 40 + 14 = 118 and 128 + 40 + 14 = 182.
// Measured in Debug at n = 2000, bytes a unit of peak and allocated: the
// sorted map 32.4 and 57.3, the hashed one 57.0 and 81.8, the held one 83.6
// and 122.8
TEST(OfficeKeptPlaces, AMapsHeldWalkCostsAnEntryOfOrderForTheCall) {
    auto sorted_map = measure_one_row<one_map_of<sgcl::sorted_map<sgcl::string, subw>>, subw>(64, 128);
    if (sorted_map.skipped) {
        GTEST_SKIP() << sorted_map.reason;
    }
    std::printf("sorted, plain records: %s", sorted_map.describe().c_str());
    EXPECT_TRUE(sorted_map.ok) << sorted_map.describe();
    auto hashed = measure_one_row<one_map_of<sgcl::map<sgcl::string, subw>>, subw>(88, 152);
    std::printf("hashed, plain records: %s", hashed.describe().c_str());
    EXPECT_TRUE(hashed.ok) << hashed.describe();
    auto held = measure_one_row<one_map_of<sgcl::map<sgcl::string, subq>>, subq>(118, 182);
    std::printf("hashed, records of a text type (held): %s", held.describe().c_str());
    EXPECT_TRUE(held.ok) << held.describe();
}

namespace {
    // ---- round 1 (the review of package 1520): a container's holder emptied by its element's code ----

    // an element whose last field is a label (its from_text the program's code)
    struct lrec {
        int64_t a = 0;
        label lb;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("lb", lb);
        }
    };

    template<class E>
    E element_of_id(int64_t id) {
        E e;
        if constexpr (std::is_same_v<E, label>) {
            e.id = id;
        } else {
            e.a = id;
            e.lb.id = id;
        }
        return e;
    }

    template<class E>
    struct vmid {
        sgcl::vector<E> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }

        void put(int k, int64_t id) {
            items.push_back(element_of_id<E>(id));
            (void)k;
        }
    };

    template<class E>
    struct mmid {
        sgcl::sorted_map<sgcl::string, E> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }

        void put(int k, int64_t id) {
            items.insert_or_assign(sgcl::string(key_of(k)), element_of_id<E>(id));
        }
    };

    template<class Mid>
    struct hwrow {
        int64_t mark = 0;
        sgcl::optional<Mid> p;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("p", p);
        }
    };

    template<class Mid>
    struct hrrow {
        int64_t mark = 0;
        sgcl::optional<Mid> p;
    };

    // Rows of four elements each (ids 1000 (r + 1) + 10 + k); the row 1 element target's last field (its label's
    // from_text) empties the optional holding the container
    template<class Mid>
    outcome holder_emptied(int64_t target) {
        sgcl::vector<hwrow<Mid>> rows;
        for (int r = 0; r < 3; ++r) {
            hwrow<Mid> w;
            w.mark = r;
            Mid m;
            for (int k = 0; k < 4; ++k) {
                m.put(k, 1000 * (r + 1) + 10 + k);
            }
            w.p = m;
            rows.push_back(w);
        }
        auto b = office::record_batch::of(rows);
        if (!b) {
            ADD_FAILURE() << b.error().message();
            return outcome{};
        }
        auto mp = sgcl::mapper<hrrow<Mid>>({
            {"mark", [](hrrow<Mid>& x, int64_t v) {
                 st.ctx = &x;
                 x.mark = v;
             }},
            {"p", &hrrow<Mid>::p, &hrrow<Mid>::p},
        });
        arm(code::text_form, target, +[] { static_cast<hrrow<Mid>*>(st.ctx)->p.reset(); }, nullptr);
        return rows_as_run(*b, mp);
    }

    // A getter's value whose destructor is the program's code too
    int64_t dtor_target = -1;
    void (*dtor_act)() = nullptr;

    struct dtor_value {
        int64_t v = 0;

        dtor_value() = default;
        dtor_value(const dtor_value&) = default;
        dtor_value& operator=(const dtor_value&) = default;
        ~dtor_value() {
            if (v == dtor_target && dtor_act) {
                auto a = dtor_act;
                dtor_act = nullptr;
                st.fired = true;
                a();
                sgcl::collector::force_collect(true);
                sgcl::collector::force_collect(true);
            }
        }

        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    struct grow_row : watched {
        int64_t id = 0;
        int64_t tail = 0;
    };

    // A key of a text type with a JSON form too: its kind is the JSON form's, its text the program's code
    struct jkey {
        int64_t n = 0;

        sgcl::string to_text() const {
            fire(code::text_form, n);
            return sgcl::string(key_of(int(n)));
        }

        // made from its text when a reader reads a map: the program's code too, its target 5000 + n
        static sgcl::optional<jkey> from_text(const sgcl::string& s) {
            jkey k;
            std::string_view v = s.as_string_view();
            k.n = v.size() > 1 ? std::stoll(std::string(v.substr(1))) : 0;
            fire(code::text_form, 5000 + k.n);
            return k;
        }

        sgcl::encoding::json to_json() const {
            return sgcl::encoding::json(n);
        }

        static sgcl::optional<jkey> from_json(const sgcl::encoding::json& j) {
            jkey k;
            k.n = j.as_int(0);
            return k;
        }

        bool operator<(const jkey& o) const {
            return n < o.n;
        }

        bool operator==(const jkey& o) const {
            return n == o.n;
        }
    };

    // a map of such keys, as a container of hwrow / hrrow
    struct jmid {
        sgcl::sorted_map<jkey, sgcl::string> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }

        void put(int k, int64_t id) {
            items.insert_or_assign(jkey{k}, sgcl::string("value " + std::to_string(id)));
        }
    };

    struct jrow {
        int64_t id = 0;
        sgcl::sorted_map<jkey, sgcl::string> m;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };
}

// rows_as: an element's code (its last field's from_text) empties the
// optional two levels up that holds the container being read, at a middle
// element and at the last, across a vector and a map, of labels and of
// records whose last field is a label: the walk throws before core appends
// the element to, or assigns the map it built into, the destroyed container
// (on the old code: the vector's growth from a null buffer, EXC_BAD_ACCESS;
// the map assigned into the destroyed map, no error)
TEST(OfficeKeptPlaces, RowsAsAContainersHolderEmptiedByItsElementsCode) {
    struct named {
        const char* name;
        outcome (*run)(int64_t);
    };
    const named kinds[] = {
        {"a vector of labels", &holder_emptied<vmid<label>>},
        {"a vector of records", &holder_emptied<vmid<lrec>>},
        {"a map of labels", &holder_emptied<mmid<label>>},
        {"a map of records", &holder_emptied<mmid<lrec>>},
    };
    size_t runs = 0;
    for (const auto& k : kinds) {
        for (int64_t target : {int64_t(2011), int64_t(2013)}) {
            outcome o = k.run(target);
            ++runs;
            std::printf("rows_as, %s, the holder emptied at %lld: %s\n", k.name, static_cast<long long>(target), text_of(o).c_str());
            EXPECT_TRUE(o.fired) << k.name << " " << target;
            EXPECT_TRUE(o.threw) << k.name << " " << target << ": " << text_of(o);
            EXPECT_EQ(o.dead, 0) << k.name << " " << target << ": " << text_of(o);
        }
    }
    EXPECT_EQ(runs, 8u);
}

// of: a getter's value (a record by value) whose destructor, run after the
// walk's check inside the entry, grows the rows: the walk throws at the next
// entry, no getter is given a destroyed row (on the old code the next getter
// was given the row from its old place: dead 1)
TEST(OfficeKeptPlaces, RecordBatchOfAGettersValueWhoseDestructorGrowsTheRows) {
    sgcl::vector<grow_row> rows(4);
    for (size_t r = 0; r < 4; ++r) {
        rows[r].id = int64_t(1000 * (r + 1));
        rows[r].tail = rows[r].id + 7;
    }
    auto view = sgcl::mapper_view<grow_row>({
        {"t", [](const grow_row& x) {
             seen(x);
             dtor_value t;
             t.v = x.id;
             return t;
         }},
        {"tail", [](const grow_row& x) {
             seen(x);
             return x.tail;
         }},
    });
    st = state_t{};
    st.ctx = &rows;
    dtor_target = 2000;
    dtor_act = +[] {
        auto& v = *static_cast<sgcl::vector<grow_row>*>(st.ctx);
        v.resize(v.size() + 4096);
    };
    outcome o;
    try {
        auto b = office::record_batch::of(rows, view);
        o.ok = bool(b);
    } catch (const std::logic_error& e) {
        o.threw = true;
        o.what = e.what();
    }
    take_state(o);
    dtor_act = nullptr;
    std::printf("of, a getter's value's destructor grows the rows: %s\n", text_of(o).c_str());
    EXPECT_TRUE(o.fired);
    EXPECT_TRUE(o.threw) << text_of(o);
    EXPECT_EQ(o.dead, 0) << text_of(o);
}

// write_rows over a deque, a random-access range that is not contiguous: the
// first row's getter pops it and appends another, the size kept: its first
// row's place moved, the walk throws (on the old code five destroyed objects
// were given to the getters and value forms and one row was skipped)
TEST(OfficeKeptPlaces, WriteRowsADequesOpenRowPoppedAndAnotherAppended) {
    sgcl::deque<srow> rows;
    for (const auto& s : srows(4)) {
        rows.push_back(s);
    }
    auto view = srow_view();
    sgcl::io::buffer out;
    auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->add_sheet(sgcl::string("S")));
    arm(code::getter, 1000, +[] {
        auto& d = *static_cast<sgcl::deque<srow>*>(st.ctx);
        d.pop_front();
        d.push_back(srow());
    }, &rows);
    outcome o;
    try {
        auto r = w->write_rows(rows, view);
        o.ok = bool(r);
    } catch (const std::logic_error& e) {
        o.threw = true;
        o.what = e.what();
    }
    take_state(o);
    EXPECT_TRUE(w->close());
    std::printf("write_rows, a deque's open row popped, another appended: %s\n", text_of(o).c_str());
    EXPECT_TRUE(o.fired);
    EXPECT_TRUE(o.threw) << text_of(o);
    EXPECT_EQ(o.dead, 0) << text_of(o);
}

// of: a map of plain values whose key's text is the program's code (a key
// type with a JSON form too, whose kind is not text): core's key order with
// each entry's node held (package 1559), every key's text made before the
// first entry is written; the key k15's to_text erases the entries before it
// in the map, none written yet: they are passed over, their values never
// read, and the five left written with their values (before package 1511
// core's sorted iteration read the erased values through its gathered places:
// fifteen empty texts; on the tip of package 1559 the walk's own iteration
// had written them before)
TEST(OfficeKeptPlaces, RecordBatchOfAKeysTextErasesTheEntriesBeforeIt) {
    sgcl::vector<jrow> rows(1);
    for (int k = 0; k < 20; ++k) {
        rows[0].m.insert_or_assign(jkey{k}, sgcl::string("value " + std::to_string(k)));
    }
    arm(code::text_form, 15, +[] {
        auto& m = static_cast<sgcl::vector<jrow>*>(st.ctx)->at(0).m;
        for (int k = 0; k < 15; ++k) {
            m.erase(jkey{k});
        }
    }, &rows);
    outcome o;
    std::string json;
    try {
        auto b = office::record_batch::of(rows);
        o.ok = bool(b);
        if (b) {
            auto c = b->column(sgcl::string_view("m"));
            ASSERT_TRUE(c);
            auto j = c->to_json(0);
            ASSERT_TRUE(j);
            json = std::string(j->to_string().as_string_view());
        }
    } catch (const std::logic_error& e) {
        o.threw = true;
        o.what = e.what();
    }
    take_state(o);
    std::printf("of, a key's to_text erases the entries before it: %s\n  m = %s\n", text_of(o).c_str(), json.c_str());
    EXPECT_TRUE(o.fired);
    EXPECT_TRUE(o.ok) << text_of(o);
    EXPECT_EQ(o.dead, 0) << text_of(o);
    EXPECT_EQ(json.find("\"\""), std::string::npos) << json;
    for (int k = 0; k < 20; ++k) {
        if (k < 15) {
            EXPECT_EQ(json.find("\"value " + std::to_string(k) + "\""), std::string::npos) << k << ": " << json;
        } else {
            EXPECT_NE(json.find("\"value " + std::to_string(k) + "\""), std::string::npos) << k << ": " << json;
        }
    }
}

// of and write_rows over a view of the rows (a slice of the program's
// vector), nobody changing the vector during the call: every row written, as
// from the vector itself (a vector grown or shrunk during the call is not
// seen through its view: the pages' limit)
TEST(OfficeKeptPlaces, RowsGivenAsAViewOfAVectorNobodyChanges) {
    {
        sgcl::vector<arow> rows = arows(4);
        const sgcl::slice<const arow> s = rows.as_slice();
        auto from_view = office::record_batch::of(s, arow_view());
        auto from_rows = office::record_batch::of(rows, arow_view());
        ASSERT_TRUE(from_view) << from_view.error().message();
        ASSERT_TRUE(from_rows) << from_rows.error().message();
        ASSERT_EQ(from_view->rows(), 4u);
        for (size_t c = 0; c < from_rows->column_count(); ++c) {
            for (uint64_t r = 0; r < 4; ++r) {
                EXPECT_EQ(std::string(from_view->column(c)->to_json(r)->to_string().as_string_view()),
                          std::string(from_rows->column(c)->to_json(r)->to_string().as_string_view()));
            }
        }
    }
    {
        sgcl::vector<srow> rows = srows(4);
        const sgcl::slice<const srow> s = rows.as_slice();
        auto write = [](const auto& range) {
            sgcl::io::buffer out;
            auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
            EXPECT_TRUE(w);
            EXPECT_TRUE(w->add_sheet(sgcl::string("S")));
            EXPECT_TRUE(w->write_rows(range, srow_view()));
            EXPECT_TRUE(w->close());
            return second_row(out);
        };
        const auto from_view = write(s);
        ASSERT_EQ(from_view.size(), 8u);
        EXPECT_EQ(from_view, write(rows));
    }
}

// rows_as: a map's key made from its text by the program's code (core calls
// the key type's from_text between the key's and the value's callbacks)
// empties the optional holding the map, at a middle key and at the last: the
// walk throws before core assigns the map it built (on the old code core
// assigned it into the destroyed map, no error)
TEST(OfficeKeptPlaces, RowsAsAMapsKeyMadeByTheProgramsCodeEmptiesItsHolder) {
    for (int64_t target : {int64_t(5001), int64_t(5003)}) {
        outcome o = holder_emptied<jmid>(target);
        std::printf("rows_as, a key's from_text empties the map's holder at %lld: %s\n", static_cast<long long>(target), text_of(o).c_str());
        EXPECT_TRUE(o.fired) << target;
        EXPECT_TRUE(o.threw) << target << ": " << text_of(o);
        EXPECT_EQ(o.dead, 0) << target << ": " << text_of(o);
    }
}

namespace {
    // A record a transform view makes as a temporary: no place in the range
    struct trow {
        int64_t id = 0;
        sgcl::string name;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
        }
    };

    trow trow_of(int64_t i) {
        return trow{i, sgcl::string("n" + std::to_string(i))};
    }

    sgcl::mapper_view<trow> trow_view() {
        return sgcl::mapper_view<trow>({{"id", &trow::id}, {"name", &trow::name}});
    }

    // Every cell of the first sheet as its text, row by row
    std::vector<std::vector<std::string>> book_cells(const sgcl::io::buffer& book) {
        std::vector<std::vector<std::string>> out;
        auto w = office::workbook::from_bytes(book.data());
        if (!w) {
            return out;
        }
        auto all = w->sheet_at(0)->read_all();
        if (!all) {
            return out;
        }
        for (const auto& r : *all) {
            auto& row = out.emplace_back();
            for (const auto& c : r) {
                row.push_back(c.type() == office::cell::kind::empty ? std::string() : std::string(c.to_string().as_string_view()));
            }
        }
        return out;
    }

    template<class R>
    std::vector<std::vector<std::string>> rows_written(const R& rows, bool viewed) {
        sgcl::io::buffer out;
        auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
        EXPECT_TRUE(w);
        EXPECT_TRUE(w->add_sheet(sgcl::string("S")));
        auto r = viewed ? w->write_rows(rows, trow_view()) : w->write_rows(rows);
        EXPECT_TRUE(r) << (r ? std::string() : std::string(r.error().message().as_string_view()));
        EXPECT_TRUE(w->close());
        return book_cells(out);
    }

    template<class R>
    concept batch_of_takes = requires(const R& r) { office::record_batch::of(r); };

    template<class R>
    constexpr bool rows_are_temporaries = !std::is_lvalue_reference_v<std::ranges::range_reference_t<const R&>>;
}

// write_rows, write_sheet and record_batch::of over ranges whose rows are
// temporaries of the range (a transform view): sized and random-access (on
// round 1's code write_rows and write_sheet did not compile: the walk took
// the place of a temporary row), sized and walked by its iteration, and
// random-access without a size. Each writes the rows a vector of the same
// records writes; of takes a contiguous range alone, whose rows always have
// places, and refuses these as it did before the package
TEST(OfficeKeptPlaces, RowsThatAreTemporariesOfTheirRange) {
    sgcl::vector<int64_t> ids;
    sgcl::vector<trow> made;
    for (int64_t i = 1; i <= 3; ++i) {
        ids.push_back(i);
        made.push_back(trow_of(i));
    }
    auto make = [](int64_t i) { return trow_of(i); };
    const auto sized_ra = ids | std::views::transform(make);
    const std::list<int64_t> listed(ids.begin(), ids.end());
    const auto sized_bi = listed | std::views::transform(make);
    const auto unsized_ra = std::views::iota(int64_t(1)) | std::views::take_while([](int64_t i) { return i <= 3; }) | std::views::transform(make);
    using SizedRa = std::remove_const_t<decltype(sized_ra)>;
    using SizedBi = std::remove_const_t<decltype(sized_bi)>;
    using UnsizedRa = std::remove_const_t<decltype(unsized_ra)>;
    static_assert(std::ranges::random_access_range<const SizedRa&> && std::ranges::sized_range<const SizedRa&> && rows_are_temporaries<SizedRa>);
    static_assert(!std::ranges::random_access_range<const SizedBi&> && std::ranges::sized_range<const SizedBi&> && rows_are_temporaries<SizedBi>);
    static_assert(std::ranges::random_access_range<const UnsizedRa&> && !std::ranges::sized_range<const UnsizedRa&> && rows_are_temporaries<UnsizedRa>);

    for (bool viewed : {false, true}) {
        const auto expected = rows_written(made, viewed);
        ASSERT_EQ(expected.size(), 4u) << viewed;
        EXPECT_EQ(expected[0], (std::vector<std::string>{"id", "name"})) << viewed;
        EXPECT_EQ(expected[3].size(), 2u) << viewed;
        EXPECT_EQ(expected[3][1], "n3") << viewed;
        EXPECT_EQ(rows_written(sized_ra, viewed), expected) << viewed;
        EXPECT_EQ(rows_written(sized_bi, viewed), expected) << viewed;
        EXPECT_EQ(rows_written(unsized_ra, viewed), expected) << viewed;
    }

    sgcl_test::TempDir dir("office-kept");
    for (const char* name : {"rows.xlsx", "rows.ods"}) {
        for (bool viewed : {false, true}) {
            auto path = sgcl::string((dir.path() / name).string());
            auto w = viewed ? office::write_sheet(path, sized_ra, trow_view()) : office::write_sheet(path, sized_ra);
            ASSERT_TRUE(w) << name << ": " << w.error().message();
            auto back = office::read_sheet<trow>(path);
            ASSERT_TRUE(back) << name << ": " << back.error().message();
            ASSERT_EQ(back->size(), 3u) << name;
            for (size_t r = 0; r < 3; ++r) {
                EXPECT_EQ((*back)[r].id, made[r].id) << name << " " << r;
                EXPECT_EQ((*back)[r].name, made[r].name) << name << " " << r;
            }
        }
    }

    static_assert(batch_of_takes<sgcl::vector<trow>>);
    static_assert(!batch_of_takes<SizedRa> && !batch_of_takes<SizedBi> && !batch_of_takes<UnsizedRa>);
}

namespace {
    // ---- record_batch::rows_as: a bytes column into the program's own byte type ----

    // A contiguous sequence of std::byte of the program's own with resize and
    // data(), its bytes inline: core could set it in one call (its resize,
    // then a copy into data()), which would write into the record the
    // program's resize destroyed; rows_as fills a program's own type that
    // lies in an optional's value a byte at a time instead (its clear, then
    // its push_back), asking after each, and one with no optional above it
    // at once (round 4: nothing the resize can empty holds it). Its resize
    // and its push_back are the program's code, each counted; every call on
    // it once destroyed is counted, data() included (DESIGN 1515, round 3)
    int rb_resizes = 0;
    int rb_pushes = 0;

    struct own_rbytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Live;

        own_rbytes() = default;
        own_rbytes(const own_rbytes& o) : n(o.n) {
            std::copy(o.buf, o.buf + 16, buf);
        }
        own_rbytes& operator=(const own_rbytes& o) {
            if (magic != Live) {
                ++st.dead;
                return *this;
            }
            n = o.n;
            std::copy(o.buf, o.buf + 16, buf);
            return *this;
        }
        ~own_rbytes() {
            *reinterpret_cast<volatile uint64_t*>(&magic) = Dead;
        }

        std::byte* begin() {
            return buf;
        }

        std::byte* end() {
            return buf + n;
        }

        const std::byte* begin() const {
            return buf;
        }

        const std::byte* end() const {
            return buf + n;
        }

        std::byte* data() {
            if (magic != Live) {
                ++st.dead;
            }
            return buf;
        }

        const std::byte* data() const {
            return buf;
        }

        size_t size() const {
            return n;
        }

        void resize(size_t k) {
            if (magic != Live) {
                ++st.dead;
                return;
            }
            ++rb_resizes;
            n = k < 16 ? k : 16;
            fire(code::own_bytes, 0);
        }

        void push_back(std::byte x) {
            if (magic != Live) {
                ++st.dead;
                return;
            }
            ++rb_pushes;
            if (n < 16) {
                buf[n++] = x;
            }
            fire(code::own_bytes, 0);   // after the byte is in
        }

        void clear() {
            if (magic != Live) {
                ++st.dead;
                return;
            }
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<own_rbytes>);

    // the record read, its bytes field the last: nothing read after it asks
    struct bsub {
        int64_t a = 0;
        own_rbytes b;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct bro {
        int64_t mark = 0;
        sgcl::optional<bsub> p;
    };

    // the record written: the same columns, the bytes a library vector
    struct bsubw {
        int64_t a = 0;
        sgcl::vector<std::byte> b;

        void describe(sgcl::field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };

    struct bwo {
        int64_t mark = 0;
        sgcl::optional<bsubw> p;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("p", p);
        }
    };
}

// rows_as: a bytes column read into the program's own byte type with resize,
// whose resize or push_back empties the optional holding the record. On the
// old code core's one-call copy called data() on the destroyed sequence and
// copied the column's bytes into the destroyed record, and the rows went on
// (dead 1, ok 1); then the program's own type in an optional's value was
// filled a byte at a time (never through its resize) and the rows ended
// with std::logic_error after its first push_back. Since package 1564 it is
// set at once, through core's assign_bytes_checked: its resize, then the
// reader's test of its places before core reads data() (DESIGN 1564); the
// rows end with std::logic_error after that one resize, nothing called on
// the type after it
TEST(OfficeKeptPlaces, RowsAsABytesFieldOfTheProgramsOwnTypeEmptiesItsHolder) {
    sgcl::vector<bwo> rows;
    for (int r = 0; r < 3; ++r) {
        bwo w;
        w.mark = r;
        w.p.emplace();
        w.p->a = 10 * r + 1;
        for (int k = 0; k < 3; ++k) {
            w.p->b.push_back(std::byte(0x41 + r + k));
        }
        rows.push_back(w);
    }
    auto b = office::record_batch::of(rows);
    ASSERT_TRUE(b) << b.error().message();
    auto m = sgcl::mapper<bro>({
        {"mark", [](bro& x, int64_t v) {
             st.ctx = &x;
             x.mark = v;
         }},
        {"p", &bro::p, &bro::p},
    });
    arm(code::own_bytes, 0, +[] { static_cast<bro*>(st.ctx)->p.reset(); }, nullptr);
    rb_resizes = 0;
    rb_pushes = 0;
    outcome o = rows_as_run(*b, m);
    std::printf("rows_as: a bytes field of the program's own type empties its holder: %s, resizes %d, push_backs %d\n", text_of(o).c_str(), rb_resizes,
                rb_pushes);
    EXPECT_TRUE(o.fired);
    EXPECT_TRUE(o.threw) << text_of(o);
    EXPECT_EQ(o.dead, 0) << text_of(o);
    EXPECT_EQ(rb_resizes, 1) << "the throw after its one resize";
    EXPECT_EQ(rb_pushes, 0) << "never a byte at a time";
}

namespace {
    // the same bytes field in a record by value of the row (no optional
    // above it): its holders are records alone, which the program's code can
    // assign but never empty or move
    struct brs {
        int64_t mark = 0;
        bsub s;
    };

    struct bws {
        int64_t mark = 0;
        bsubw s;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("s", s);
        }
    };
}

// rows_as: the program's own byte type in a record by value of the row, with
// no optional above it, is set at once (round 4): its resize once a row, no
// push_back, the program's code at its resize free to change the record
// around it (here the field before it), nothing destroyed and the rows read
// whole. A type with an optional above it is set at once too since package
// 1564, its places tested after its resize (the test above)
TEST(OfficeKeptPlaces, RowsAsABytesFieldOfTheProgramsOwnTypeWithNoOptionalAboveIsSetAtOnce) {
    sgcl::vector<bws> rows;
    for (int r = 0; r < 3; ++r) {
        bws w;
        w.mark = r;
        w.s.a = 10 * r + 1;
        for (int k = 0; k < 3; ++k) {
            w.s.b.push_back(std::byte(0x41 + r + k));
        }
        rows.push_back(w);
    }
    auto b = office::record_batch::of(rows);
    ASSERT_TRUE(b) << b.error().message();
    auto m = sgcl::mapper<brs>({
        {"mark", [](brs& x, int64_t v) {
             st.ctx = &x;
             x.mark = v;
         }},
        {"s", &brs::s, &brs::s},
    });
    arm(code::own_bytes, 0, +[] { static_cast<brs*>(st.ctx)->s.a = -1; }, nullptr);
    rb_resizes = 0;
    rb_pushes = 0;
    outcome o;
    std::vector<std::string> got;
    std::vector<int64_t> before;
    try {
        o.ok = true;
        for (auto& r : b->rows_as(m)) {
            if (!r) {
                o.ok = false;
                o.what = std::string(r.error().message().as_string_view());
                break;
            }
            got.emplace_back(reinterpret_cast<const char*>(r->s.b.buf), r->s.b.n);
            before.push_back(r->s.a);
        }
    } catch (const std::logic_error& e) {
        o.threw = true;
        o.what = e.what();
    }
    take_state(o);
    std::printf("rows_as: a bytes field of the program's own type with no optional above: %s, resizes %d, push_backs %d\n", text_of(o).c_str(), rb_resizes,
                rb_pushes);
    EXPECT_TRUE(o.fired);
    EXPECT_FALSE(o.threw) << text_of(o);
    EXPECT_TRUE(o.ok) << text_of(o);
    EXPECT_EQ(o.dead, 0) << text_of(o);
    EXPECT_EQ(rb_resizes, 3) << "once a row";
    EXPECT_EQ(rb_pushes, 0) << "set at once";
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0], "ABC");
    EXPECT_EQ(got[1], "BCD");
    EXPECT_EQ(got[2], "CDE");
    ASSERT_EQ(before.size(), 3u);
    EXPECT_EQ(before[0], -1) << "the program's change at the resize stands";
    EXPECT_EQ(before[1], 11);
    EXPECT_EQ(before[2], 21);
}

namespace office_wbytes {
    // A bytes column written by record_batch::of from the program's own
    // contiguous byte type (DESIGN 1515, round 5): its size() and its data()
    // are the program's code, which here runs the case's change once at the
    // call the case names and collects; every read of it once destroyed is
    // counted. Core reads the bytes of such a type with resize through its
    // data(), of one without resize through its iteration
    enum class at : uint8_t { size, data };

    void (*act)() = nullptr;
    at where = at::size;
    bool armed = false;
    bool fired = false;
    int dead = 0;
    void* kept = nullptr;

    void fire(at a) {
        if (armed && act && where == a) {
            armed = false;
            fired = true;
            act();
            sgcl::collector::force_collect(true);
            sgcl::collector::force_collect(true);
        }
    }

    template<bool Resize>
    struct wbt {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;
        uint64_t magic = Live;

        wbt() = default;
        wbt(const wbt& o) : n(o.n) {
            std::copy(o.buf, o.buf + 16, buf);
        }
        wbt& operator=(const wbt& o) {
            n = o.n;
            std::copy(o.buf, o.buf + 16, buf);
            return *this;
        }
        ~wbt() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        void touch(at a) const {
            if (magic != Live) {
                ++dead;
                return;
            }
            fire(a);
        }
        void check() const {
            if (magic != Live) {
                ++dead;
            }
        }
        std::byte* begin() {
            check();
            return buf;
        }
        std::byte* end() {
            check();
            return buf + n;
        }
        const std::byte* begin() const {
            check();
            return buf;
        }
        const std::byte* end() const {
            check();
            return buf + n;
        }
        std::byte* data() {
            touch(at::data);
            return buf;
        }
        const std::byte* data() const {
            touch(at::data);
            return buf;
        }
        size_t size() const {
            touch(at::size);
            return n;
        }
        void resize(size_t k) requires Resize {
            n = k < 16 ? k : 16;
        }
        void push_back(std::byte x) {
            if (n < 16) {
                buf[n++] = x;
            }
        }
        void clear() {
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<wbt<true>>);

    // the row: the bytes in their own optional, or the row's own field
    template<class B>
    struct wrow {
        int64_t mark = 0;
        sgcl::optional<B> ob;
        B rb;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("ob", ob);
            f.add("rb", rb);
        }
    };

    // the same row read back by the library's types
    struct back {
        int64_t mark = 0;
        sgcl::optional<sgcl::vector<std::byte>> ob;
        sgcl::vector<std::byte> rb;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("ob", ob);
            f.add("rb", rb);
        }
    };

    struct result {
        bool fired = false;
        bool threw = false;
        bool ok = false;
        int dead = 0;
        int64_t mark = 0;
        std::string rb;
        std::string what;
    };

    // own_optional: the row's optional emptied by the bytes' code; else the
    // row's own field, its code changing the row's mark
    template<class B>
    SGCL_NOINLINE result write_with(bool own_optional, at a) {
        result o;
        off_frame([&] {
            sgcl::vector<wrow<B>> rows;
            rows.push_back(wrow<B>{});
            wrow<B>& w = rows[0];
            w.mark = 1;
            if (own_optional) {
                w.ob.emplace();
                for (char c : {'A', 'B', 'C'}) {
                    w.ob->push_back(std::byte(c));
                }
                act = [] { static_cast<wrow<B>*>(kept)->ob.reset(); };
            } else {
                for (char c : {'A', 'B', 'C'}) {
                    w.rb.push_back(std::byte(c));
                }
                act = [] { static_cast<wrow<B>*>(kept)->mark = -1; };
            }
            kept = &w;
            where = a;
            fired = false;
            dead = 0;
            armed = true;
            try {
                auto b = office::record_batch::of(rows);
                armed = false;
                o.ok = bool(b);
                if (!b) {
                    o.what = std::string(b.error().message().as_string_view());
                } else {
                    for (auto& r : b->rows_as(sgcl::mapper<back>())) {
                        if (r) {
                            o.mark = r->mark;
                            o.rb.assign(reinterpret_cast<const char*>(r->rb.data()), r->rb.size());
                        }
                    }
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = false;
            kept = nullptr;
            act = nullptr;
            o.fired = fired;
            o.dead = dead;
        });
        settle_heap();
        return o;
    }
}

// record_batch::of: a bytes column from the program's own type, whose size()
// and data() are the program's code. In its own optional, which that code
// empties, the walk finds its open places where they were after each call and
// throws, nothing of the destroyed value read after (dead 0): after its
// size(), and, for a type with resize, after its data(); the row's own field,
// around which the code changes the row's other field, is written whole. On
// round 4 (6b0354538) the walk read the bytes through data() and size() with
// no place found again between or after: size() called on the value its
// data() had destroyed (dead 1) and the batch made; after a size() that
// destroyed it, the block data() gave read with no word; a type without
// resize read through its iteration, its size() never called (DESIGN 1515,
// round 5)
TEST(OfficeKeptPlaces, RecordBatchOfFindsAProgramsOwnBytesTypeGoodAfterItsCode) {
    using office_wbytes::at;
    int cases = 0;
    auto expect = [&](bool own_optional, at a, bool by_data, const office_wbytes::result& o) {
        ++cases;
        const char* call = a == at::size ? "size()" : "data()";
        std::printf("record_batch::of, bytes of the program's own type (%s), code at %s, %s: fired %d threw %d ok %d dead %d %s\n",
                    by_data ? "data()" : "its iteration", call, own_optional ? "its own optional emptied" : "the row's field", int(o.fired), int(o.threw), int(o.ok),
                    o.dead, o.what.c_str());
        EXPECT_TRUE(o.fired) << call << " " << own_optional;
        EXPECT_EQ(o.dead, 0) << call << " " << own_optional << ": a read of the destroyed bytes";
        if (own_optional) {
            EXPECT_TRUE(o.threw) << call << " " << o.what;
        } else {
            EXPECT_FALSE(o.threw) << o.what;
            EXPECT_TRUE(o.ok) << o.what;
            EXPECT_EQ(o.rb, "ABC") << call;
        }
    };
    for (bool own_optional : {true, false}) {
        expect(own_optional, at::size, true, office_wbytes::write_with<office_wbytes::wbt<true>>(own_optional, at::size));
        expect(own_optional, at::data, true, office_wbytes::write_with<office_wbytes::wbt<true>>(own_optional, at::data));
        expect(own_optional, at::size, false, office_wbytes::write_with<office_wbytes::wbt<false>>(own_optional, at::size));
    }
    EXPECT_EQ(cases, 6);
}

namespace {
    // ---- record_batch::rows_as: a program's own sequence in place ----

    // The std::vector shape of the program's own (a clear and a push_back of
    // no result: core's read_elements in place, which gives the point after
    // each to the reader's more()): its clear and each push_back are the
    // program's code, the case's change at the target (0 the clear, an
    // element's value its add), after the call's own work; one destroyed is
    // counted (dead) and touched no more
    struct pseq : watched {
        using value_type = int64_t;
        std::vector<int64_t> items;

        const int64_t* begin() const {
            return items.data();
        }
        const int64_t* end() const {
            return items.data() + items.size();
        }
        size_t size() const {
            return items.size();
        }
        void push_back(int64_t v) {
            if (*reinterpret_cast<const volatile uint64_t*>(&magic) != Live) {
                ++st.dead;
                return;
            }
            items.push_back(v);
            fire(code::container, v);
        }
        void clear() {
            if (*reinterpret_cast<const volatile uint64_t*>(&magic) != Live) {
                ++st.dead;
                return;
            }
            items.clear();
            fire(code::container, 0);
        }
    };

    struct lrow_w {
        int64_t mark = 0;
        sgcl::optional<sgcl::vector<int64_t>> p;

        void describe(sgcl::field_list& f) {
            f.add("mark", mark);
            f.add("p", p);
        }
    };

    struct lrow_r {
        int64_t mark = 0;
        sgcl::optional<pseq> p;
    };
}

// rows_as: a list column read into a program's own sequence in place whose
// clear or add empties the optional holding it (the arrow list reader's
// more(), DESIGN 1568 round 2): the rows end with std::logic_error, the
// destroyed container asked nothing more. On 320d79259 the reader's more()
// tested nothing after the program's clear and adds: core went on adding
// into the destroyed container
TEST(OfficeKeptPlaces, RowsAsIntoTheProgramsInPlaceSequenceEmptiedByItsCode) {
    sgcl::vector<lrow_w> rows;
    for (int r = 0; r < 3; ++r) {
        lrow_w w;
        w.mark = r;
        w.p = sgcl::vector<int64_t>{1000 * (r + 1) + 1, 1000 * (r + 1) + 2, 1000 * (r + 1) + 3};
        rows.push_back(w);
    }
    auto b = office::record_batch::of(rows);
    ASSERT_TRUE(b) << b.error().message();
    auto m = sgcl::mapper<lrow_r>({
        {"mark", [](lrow_r& x, int64_t v) {
             st.ctx = &x;
             x.mark = v;
         }},
        {"p", &lrow_r::p, &lrow_r::p},
    });
    int cases = 0;
    for (int64_t target : {int64_t(0), int64_t(2001), int64_t(2003)}) {   // the clear, the first add and the last add of a row
        arm(code::container, target, +[] { static_cast<lrow_r*>(st.ctx)->p.reset(); }, nullptr);
        outcome o = rows_as_run(*b, m);
        std::printf("rows_as: a program's in-place sequence emptied at %lld: %s\n", static_cast<long long>(target), text_of(o).c_str());
        EXPECT_TRUE(o.fired) << target;
        EXPECT_TRUE(o.threw) << target << ": " << text_of(o);
        EXPECT_EQ(o.dead, 0) << target << ": " << text_of(o);
        ++cases;
    }
    EXPECT_EQ(cases, 3);
}
