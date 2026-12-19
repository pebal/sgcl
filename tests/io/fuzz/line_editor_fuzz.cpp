//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The line editor's machine (io/line_editor.h: detail::LineEditing) on any
// bytes as keys: escape sequences cut anywhere, UTF-8 broken, pastes left
// open, Tabs with a completion of several candidates, the history walked.
// What must hold: no crash; the cursor never past the line; the line is
// UTF-8 (the editor makes U+FFFD of what is none); the screen written for
// a refresh never holds a raw byte of the input below 0x20 but ESC, CR, LF,
// BEL and TAB (what the editor writes itself), and every ESC in it starts
// the editor's own CSI (ESC [), no C1 control in it: a history entry and a
// completion that hold ESC ] (OSC) and U+009B (CSI) are drawn escaped
// (audit io-slog 14). The line a Tab gives the completion, the UTF-8 the
// editor keeps through every edit (DESIGN 594), is the line encoded at once
// and the cursor's byte the cursor's characters' (at the Tabs numbered by a
// power of two and those on a line under 256 bytes: each Tab would make the
// check quadratic).
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/line_editor_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
// fuzz timeout: 300 (every key a refresh, which costs the room and never the line: 1 MiB of keys on a line of 60 000 combining marks, the dearest form measured, 100 s under the sanitizers and libFuzzer's comparison tracing at load 11, half of it this harness's look at every byte drawn; the stage close's input of 298 331 bytes, seed large-regression-timeout-tabs-on-a-long-line, 8.5 s; DESIGN 954)
#include <sgcl/io/line_editor.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool valid_utf8(std::string_view s) {
        size_t i = 0;
        while (i < s.size()) {
            const unsigned char b = static_cast<unsigned char>(s[i]);
            const size_t n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
            if (!n || i + n > s.size()) {
                return false;
            }
            for (size_t k = 1; k < n; ++k) {
                if ((static_cast<unsigned char>(s[i + k]) >> 6) != 2) {
                    return false;
                }
            }
            i += n;
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    vector<string> history = {"first", "second line", "日本語", "osc\x1b]0;title\x07", "c1\xc2\x9b" "2J"};
    const io::detail::LineEditing* editor = nullptr;
    size_t tabs = 0;
    function<vector<string>(string_view, size_t)> complete = [&editor, &tabs](string_view line, size_t cursor) {
        check(cursor <= line.size());
        const size_t tab = ++tabs;
        if (line.size() < 256 || (tab & (tab - 1)) == 0) {   // incremental == one-shot
            const std::string whole = editor->line();
            check(line == whole);
            size_t bytes = 0;
            for (size_t k = 0; k < editor->cursor(); ++k) {
                const unsigned char b = static_cast<unsigned char>(whole[bytes]);
                bytes += b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
            }
            check(bytes == cursor);
        }
        const std::string_view before = line.substr(0, cursor);
        vector<string> out;
        for (const char* c : {"help", "hello", "héllo", "quit", "hx\x1b]52;c;eA==\x07", "hy\xe2\x80\xae"}) {
            if (std::string_view(c).substr(0, before.size()) == before) {
                out.push_back(string(c));
            }
        }
        return out;
    };
    function<int(char32_t)> width;
    const int columns = size ? 2 + data[0] % 100 : 80;
    io::detail::LineEditing editing("> ", columns, &history, &complete, &width);
    editor = &editing;
    std::string screen = editing.start();
    for (size_t i = 0; i < size; ++i) {
        screen.clear();
        auto outcome = editing.feed(data[i], screen);
        // the line written out is as long as the line: every 4096th key and
        // the last (each key would make the check quadratic in the input)
        check(editing.cursor() <= (size_t(1) << 16));   // LineEditing::MaxLine, the longest line taken
        if (i % 4096 == 0 || i + 1 == size) {
            check(editing.cursor() <= editing.line().size());
        }
        for (size_t k = 0; k < screen.size(); ++k) {
            const unsigned char c = static_cast<unsigned char>(screen[k]);
            check(c >= 0x20 || c == 0x1b || c == '\r' || c == '\n' || c == '\a' || c == '\t');
            check(c != 0x1b || (k + 1 < screen.size() && screen[k + 1] == '['));
            check(!(c == 0xC2 && k + 1 < screen.size() && static_cast<unsigned char>(screen[k + 1]) >= 0x80 &&
                    static_cast<unsigned char>(screen[k + 1]) <= 0x9F));
        }
        check(editing.paste_held() <= (size_t(1) << 18));
        if (outcome != io::detail::LineEditing::Outcome::more) {
            check(valid_utf8(editing.line()));
            break;
        }
    }
    check(valid_utf8(editing.line()));
    return 0;
}
