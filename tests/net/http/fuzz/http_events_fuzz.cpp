//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The event stream's interpretation (http::event_reader's parser) on any
// bytes, and an event's text read back. The first byte picks the path (bit
// 0) and how the bytes are cut (the rest). What must hold:
//   - the events a stream gives are the same whatever pieces it comes in
//     (a CR at a piece's end, a BOM cut over pieces), and so is whether
//     it passed the limit;
//   - the events, and an event_reader's last_event_id() and retry() after
//     each event and at the end, are the oracle's: a model of WHATWG HTML
//     §9.2.6 written here from the spec, line by line (the last event ID
//     buffer set by an id field, copied to the last event ID string at
//     each dispatch, with data or without; a retry field setting the
//     reconnection time when it is read; the end dispatching nothing), the
//     reader fed whole and in pieces; with the limit passed, the events
//     and values given before it a prefix of the oracle's;
//   - no event has an empty type, an id with CR, LF or NUL;
//   - an event written (its type and id of one line, its data any bytes)
//     and read back is the same type, id and data, CR and CRLF in the
//     data read as LF.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/http_events_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/http/events.h>
#include <src/net/http/events_state.h>
#include <sgcl/io/stream.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    using namespace sgcl::net::http::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Result {
        std::vector<std::string> events;
        bool too_large = false;
        std::string last_id;

        bool operator==(const Result&) const = default;
    };

    std::string ms_text(std::optional<int64_t> ms) {
        return ms ? std::to_string(*ms) : std::string("-");
    }

    // Fields joined with their lengths, so that no byte of a field (any
    // byte may stand in an id or data) makes two lists look the same
    std::string field(std::string_view v) {
        return std::to_string(v.size()) + ':' + std::string(v);
    }

    std::string event_line(std::string_view type, std::string_view id, std::string_view data, std::optional<int64_t> retry) {
        return field(type) + field(id) + field(data) + field(ms_text(retry));
    }

    std::string shown_line(std::string_view id, std::optional<int64_t> retry) {
        return field(id) + field(ms_text(retry));
    }

    // The oracle: §9.2.6 read from the spec, a line at a time, all of it
    // the harness's own (out of the count). The events with their block's
    // retry; after each, the last event ID string at its dispatch and the
    // reconnection time then; at the end, both after the last whole line.
    // `as_duration`: a retry as a duration holds it, saturated at its
    // largest (what the reader gives), else the parser's milliseconds
    struct Model {
        std::vector<std::string> events;
        std::vector<std::string> shown;
        std::string end;
        std::string end_id;
    };

    Model model(std::string_view b, bool as_duration) {
        Model m;
        std::string data, type, buffer, last_id;
        std::optional<int64_t> reconnection, block_retry;
        size_t i = b.substr(0, 3) == "\xEF\xBB\xBF" ? 3 : 0;   // one BOM at the start
        for (;;) {
            const size_t end = b.find_first_of("\r\n", i);
            if (end == std::string_view::npos) {
                break;   // a line the end cut: never processed
            }
            const std::string_view line = b.substr(i, end - i);
            i = end + (b[end] == '\r' && end + 1 < b.size() && b[end + 1] == '\n' ? 2 : 1);
            if (line.empty()) {
                last_id = buffer;   // dispatch, step 1
                if (!data.empty()) {
                    data.pop_back();
                    m.events.push_back(event_line(type.empty() ? "message" : type, last_id, data, block_retry));
                    m.shown.push_back(shown_line(last_id, reconnection));
                }
                data.clear();
                type.clear();
                block_retry.reset();
                continue;
            }
            if (line.front() == ':') {
                continue;
            }
            const size_t colon = line.find(':');
            const std::string_view field = line.substr(0, colon);
            std::string_view value = colon == std::string_view::npos ? std::string_view() : line.substr(colon + 1);
            if (!value.empty() && value.front() == ' ') {
                value.remove_prefix(1);
            }
            if (field == "event") {
                type = value;
            } else if (field == "data") {
                data += value;
                data += '\n';
            } else if (field == "id") {
                if (value.find('\0') == std::string_view::npos) {
                    buffer = value;
                }
            } else if (field == "retry") {
                if (!value.empty() && std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                    int64_t v = 0;
                    auto r = std::from_chars(value.data(), value.data() + value.size(), v);
                    v = r.ec == std::errc() ? v : INT64_MAX / 1000000;   // the library's own cap of a value past int64 (the spec leaves it)
                    if (as_duration) {
                        v = std::min<int64_t>(v, INT64_MAX / 1000000);   // a duration's nanoseconds saturate
                    }
                    reconnection = v;
                    block_retry = v;
                }
            }
        }
        m.end = shown_line(last_id, reconnection);
        m.end_id = last_id;
        return m;
    }

    Result run(std::string_view bytes, size_t piece, size_t limit) {
        EventParser p(limit);
        sgcl::vector<ParsedEvent> out;
        Result r;
        size_t step = piece ? piece : std::max<size_t>(bytes.size(), 1);
        for (size_t i = 0; i < bytes.size(); i += step) {
            if (!p.feed(bytes.data() + i, std::min(step, bytes.size() - i), out)) {
                r.too_large = true;
                break;
            }
        }
        if (!r.too_large) {
            p.finish(out);
        }
        // the comparison's own strings (each event's id written out again)
        // are the harness's, not the parser's: out of the count
        sgcl_fuzz::unmetered off;
        for (size_t k = 0; k < out.size(); ++k) {
            const ParsedEvent& e = out[k];
            check(e.id.as_string_view().find_first_of(std::string_view("\r\n\0", 3)) == std::string_view::npos);
            if (e.marker()) {
                // no data, never two in a row (one for a run of dispatches)
                check(e.data.empty() && (k == 0 || !out[k - 1].marker()));
                r.events.push_back("<mark>" + event_line("", e.id.as_string_view(), "", e.retry ? std::optional<int64_t>(*e.retry) : std::nullopt));
                continue;
            }
            r.events.push_back(event_line(e.type, e.id.as_string_view(), e.data, e.retry ? std::optional<int64_t>(*e.retry) : std::nullopt));
        }
        r.last_id = std::string(p.last_id().as_string_view());
        return r;
    }

    // A body over the input where it lies (libFuzzer's buffer), at most
    // `piece` bytes a read (0: what the reader asks for)
    struct Pieces : io::mixin::reader<Pieces> {
        using families = sgcl::families<io::family::reader>;

        const char* data = nullptr;
        size_t size = 0;
        size_t at = 0;
        size_t piece = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t n = std::min(out.size(), size - at);
            if (piece) {
                n = std::min(n, piece);
            }
            std::copy(data + at, data + at + n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }
    };

    // What an event_reader gives and shows, in the oracle's form
    struct Read {
        std::vector<std::string> events;
        std::vector<std::string> shown;
        std::string end;
        bool too_large = false;
    };

    Read read(std::string_view bytes, size_t piece, size_t limit) {
        tracked_ptr src = make_tracked<Pieces>();
        src->data = bytes.data();
        src->size = bytes.size();
        src->piece = piece;
        net::http::event_reader r(io::reader(src), limit);
        Read got;
        auto shown = [&] {
            auto rt = r.retry();
            return shown_line(r.last_event_id().as_string_view(), rt ? std::optional<int64_t>(rt->milliseconds()) : std::nullopt);
        };
        for (;;) {
            auto e = r.next();
            if (!e) {
                check(e.error().code() == net::errc::body_too_large);
                got.too_large = true;
                break;
            }
            sgcl_fuzz::unmetered off;
            if (!*e) {
                got.end = shown();
                break;
            }
            const net::http::event& v = **e;
            got.events.push_back(event_line(v.type.as_string_view(), v.id.as_string_view(), v.data.as_string_view(), v.retry ? std::optional<int64_t>(v.retry->milliseconds()) : std::nullopt));
            got.shown.push_back(shown());
        }
        return got;
    }

    template<class V>
    bool prefix(const V& part, const V& all) {
        return part.size() <= all.size() && std::equal(part.begin(), part.end(), all.begin());
    }

    // The reader's events and values against the oracle's: all of them, or
    // a prefix when the limit ended the stream
    void against(const Read& r, const Model& m) {
        if (r.too_large) {
            check(prefix(r.events, m.events) && prefix(r.shown, m.shown));
            return;
        }
        check(r.events == m.events);
        check(r.shown == m.shown);
        check(r.end == m.end);
    }

    void stream(uint8_t mode, std::string_view bytes) {
        const size_t limit = mode & 2 ? 64 : 1 << 20;
        Model m, raw;
        {
            sgcl_fuzz::unmetered off;
            m = model(bytes, true);
            raw = model(bytes, false);
        }
        against(read(bytes, 0, limit), m);
        against(read(bytes, 1 + (mode >> 2), limit), m);
        Result whole = run(bytes, 0, limit);
        Result cut = run(bytes, 1 + (mode >> 2), limit);
        if (whole.too_large || cut.too_large) {
            // the limit met in pieces may be met before the events a whole read would give: only that both meet it
            check(whole.too_large == cut.too_large);
            return;
        }
        check(whole == cut);
        // the parser's events (its markers aside) are the oracle's, and its
        // last event ID string the oracle's at the end
        sgcl_fuzz::unmetered off;
        std::vector<std::string> events;
        for (auto& e : whole.events) {
            if (e.rfind("<mark>", 0) != 0) {
                events.push_back(e);
            }
        }
        check(events == raw.events);
        check(whole.last_id == raw.end_id);
    }

    void written(std::string_view input) {
        // type NUL id NUL data
        auto a = input.find('\0');
        auto b = a == std::string_view::npos ? a : input.find('\0', a + 1);
        if (b == std::string_view::npos) {
            return;
        }
        net::http::event e;
        e.type = string(input.substr(0, a));
        e.id = string(input.substr(a + 1, b - a - 1));
        e.data = string(input.substr(b + 1));
        auto text = event_text(e);
        auto one_line = [](std::string_view v) { return v.find_first_of(std::string_view("\r\n\0", 3)) == std::string_view::npos; };
        if (!one_line(e.type.as_string_view()) || !one_line(e.id.as_string_view())) {
            check(!text);
            return;
        }
        check(text.has_value());
        EventParser p(1 << 22);
        sgcl::vector<ParsedEvent> out;
        check(p.feed(text->data(), text->size(), out));
        check(out.size() == 1);
        std::string data;
        std::string_view d = e.data.as_string_view();
        for (size_t i = 0; i < d.size(); ++i) {
            if (d[i] == '\r') {
                data += '\n';
                if (i + 1 < d.size() && d[i + 1] == '\n') {
                    ++i;
                }
            } else {
                data += d[i];
            }
        }
        std::string type(e.type.as_string_view());
        // a type a reader would take the text of a field for: what a field reads it as
        check(out[0].type == (type.empty() ? std::string("message") : type));
        check(out[0].id.as_string_view() == e.id.as_string_view());
        check(out[0].data == data);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    if (mode & 1) {
        written(rest);
    } else {
        stream(mode, rest);
    }
    return 0;
}
