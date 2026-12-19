// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that reads sgcl/fixture/elements.hxx, whose
// lines say what the lint must find for V8-V10 at the declarations. Each line with an "expect:" comment says what the
// lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/elements.hxx"
#include <algorithm>
#include <cstddef>
#include <memory>
#include <span>
#include <utility>

namespace sgcl::fixture {
    struct ElementStore {
        vector<int> kept;
        vector<byte> bytes;
        function<size_t()> job;
        vector<slice<const byte>> slices;
        slice<const byte> piece;
    };
    namespace {
        size_t span_reads(span<const byte> data) { return data.size(); }
        void keeps_it(const vector<int>& values, ElementStore& s) { s.kept = values; }
        size_t bytes_of(std::span<const byte> b) { return b.size(); }
        span<const byte> view_bytes(string_view t) { return std::as_bytes(std::span<const char>(t.data(), t.size())); }
    }
    void run_later(const function<size_t()>& f);
    ElementStore& element_store();
    size_t outside_count(const vector<int>& values);
    size_t outside_text(string_view text);

    int sum_of(const vector<int>& values) {
        int s = 0;
        for (int v : values) s += v;
        return s;
    }
    size_t count_of(const dynamic_array<double>& values) { return values.size(); }
    bool starts_with_one(const array<int, 4>& values) { return values[0] == 1; }
    int last_of(const inplace_vector<int, 8>& values) { return values.back(); }
    size_t written(const slice<const byte>& data) { return span_reads(data); }
    int max_of(const slice<int>& values) { return *std::max_element(values.begin(), values.end()); }
    size_t names_size(const vector<string>& names) {
        size_t n = 0;
        for (const auto& s : names) n += s.size();
        return n;
    }
    int sorted_first(const vector<int>& values) {
        vector<int> copy = values;
        std::sort(copy.begin(), copy.end(), [&](int a, int b) { return values.size() > 0 && a < b; });
        return copy.empty() ? 0 : copy[0];
    }
    int indexed(const vector<int>& values) {
        return [&] { return values.empty() ? 0 : values[0]; }();
    }
    size_t room_plain(const vector<int>& values) { return values.capacity(); }
    int use_first() { return first_of(vector<int>{1, 2}); }

    void holder::set(const vector<int>& values) { kept = values; }
    void holder::add(const vector<int>& values) { kept.insert(kept.end(), values.begin(), values.end()); }
    vector<int> copy_of(const vector<int>& values) { return values; }
    slice<const byte> piece_of(const vector<byte>& data) { return data.as_slice(); }
    void later(const vector<int>& values) {
        element_store().job = [values] { return values.size(); };
    }
    async::task<size_t> async_count(const vector<int>& values) { co_return values.size(); }
    void passed_keeping(const vector<int>& values) { keeps_it(values, element_store()); }
    void through_local(const vector<int>& values) {
        vector<int> copy = values;
        element_store().kept = copy;
    }
    void use_bag() {
        bag<int> b;
        b.put(vector<int>{1});
    }
    void store_ints(const vector<int>& values) { element_store().kept = values; }
    size_t use_maybe_keep() { return maybe_keep(vector<int>{1}); }
    size_t use_shelf() {
        pocket<int> p;
        (void)p;
        shelf<vector<int>> s;
        return s.get(vector<int>{});
    }

    void elsewhere(const vector<int>& values) { (void)outside_count(values); }
    void handed_on(const vector<int>& values) {
        run_later([&] { return values.size(); });  // expect: T1
    }
    size_t shape::draw(const vector<int>& points) { return points.size(); }
    size_t square::draw(const vector<int>& points) { return points.size() + 1; }

    void sink(vector<int> values) { element_store().kept = std::move(values); }
    void std_one(const std::vector<int>& values) { (void)values.size(); }
    size_t text_piece(const string_slice& text) { return text.size(); }
    size_t room_of(const vector<tracked_ptr<element_node>>& nodes) { return nodes.capacity(); }
    size_t owner_of(const slice<const tracked_ptr<element_node>>& nodes) { return nodes.owner() ? nodes.size() : 0; }
    namespace detail {
        size_t hidden(const vector<int>& values) { return values.size(); }
    }
    size_t Hidden::size_of(const vector<int>& values) { return values.size(); }

    size_t checksum(const string& data) {
        size_t n = 0;
        for (auto b : data.as_span()) n += size_t(b);
        return n;
    }
    size_t digest(string_view data) { return bytes_of(std::as_bytes(std::span<const char>(data.data(), data.size()))); }
    void keep_bytes(string_view data) {
        auto b = std::as_bytes(std::span<const char>(data.data(), data.size()));
        element_store().bytes = vector<byte>(b.begin(), b.end());
    }
    size_t piece_bytes(const string_slice& data) { return span_reads(data.as_span()); }
    size_t text_and_bytes(const string& data) { return data == "x" ? 0 : span_reads(data.as_span()); }
    size_t to_outside(string_view data) { return outside_text(data); }
    size_t through_helper(string_view data) { return span_reads(view_bytes(data)); }
    note::note(span<const byte> bytes) { element_store().bytes = vector<byte>(bytes.begin(), bytes.end()); }
    namespace {
        async::task<size_t> bytes_later(span<const byte> b) { co_return b.size(); }
        void deep6(span<const byte> b) { element_store().bytes = vector<byte>(b.begin(), b.end()); }
        void deep5(span<const byte> b) { deep6(b); }
        void deep4(span<const byte> b) { deep5(b); }
        void deep3(span<const byte> b) { deep4(b); }
        void deep2(span<const byte> b) { deep3(b); }
        void deep1(span<const byte> b) { deep2(b); }
    }
    void bytes_to_task(string_view text) {
        (void)bytes_later(std::as_bytes(std::span<const char>(text.data(), text.size())));
    }
    size_t bytes_swap(const string& text) {
        slice<const byte> b(text);
        std::swap(element_store().piece, b);
        return 0;
    }
    void bytes_deep(string_view text) { deep1(std::as_bytes(std::span<const char>(text.data(), text.size()))); }
    void into_pointer(const slice<const byte>& s, vector<slice<const byte>>* out) { out->push_back(s); }
    void via_alias(const slice<const byte>& s) {
        auto* to = &element_store().slices;
        to->push_back(s);
    }
    void swapped(const slice<const byte>& s) {
        slice<const byte> c = s;
        std::swap(element_store().piece, c);
    }
    void exchanged(const slice<const byte>& s) { (void)std::exchange(element_store().piece, s); }
    void bound(const slice<const byte>& s) {
        auto [piece, n] = std::make_pair(s, s.size());
        element_store().piece = piece;
    }
    void constructed(const slice<const byte>& s) { std::construct_at(&element_store().piece, s); }  // never run
}

namespace sgcl::inline v1::mixin {
    size_t fixture_ops::count(const vector<int>& values) const { return values.size(); }
}

namespace sgcl::inline v1 {
    bool array<fixture::element_tag, 1>::same(const array& other) const { return this == &other; }
}
