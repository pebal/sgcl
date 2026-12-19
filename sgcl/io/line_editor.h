//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::io {
    // A line read from a terminal with the editing a shell gives it, Go's
    // golang.org/x/term Terminal and linenoise: the cursor moved by the
    // arrows, Home and End and the Emacs keys (^A ^E ^B ^F, Alt-B Alt-F,
    // Ctrl and the arrows by words), characters deleted and cut (Backspace,
    // Delete, ^D, ^K, ^U, ^W, Alt-D, ^Y brings the last cut back, ^T swaps
    // two), the history (Up, Down, ^P, ^N), completion by a function of the
    // program's (Tab), ^L for a clear screen, a paste taken as text
    // (bracketed paste: what is pasted is never a key). The text is UTF-8;
    // a character's columns come from a small table of the wide and the
    // combining ones (East Asian Wide and Fullwidth, emoji: 2; combining
    // marks, zero-width joiners and variation selectors: 0), or from the
    // program (line_editor_options::width, txt::columns for the whole of
    // Unicode's tables). A line wider than the terminal scrolls.
    //
    // On the program's own terminal (the default constructor) the terminal
    // is put in raw mode for each read and given back after it; when the
    // standard input is no terminal (a pipe, a file) a line is read as it
    // comes, without editing. Over any other stream (an SSH channel, a
    // pty's master: the second constructor) the bytes are the keys and the
    // screen as they are, the stream's other end being the terminal; the
    // columns are given and set again when the other end says it changed.

    struct line_editor_options {
        // The lines that may complete the text before the cursor, whole:
        // given the line and the cursor's byte in it (the text before the
        // cursor is line.substr(0, cursor)); one replaces that text,
        // several put their common beginning and, at a second Tab, are
        // listed under the line. The line is a view of the UTF-8 the
        // editor keeps beside the line through every edit, valid for the
        // call only (string(line) keeps it): a Tab copies nothing
        function<vector<string>(string_view line, size_t cursor)> complete;

        // The columns of a character, 0, 1 or 2; the table of the library
        // when empty
        function<int(char32_t)> width;
        size_t history_size = 1000;
    };

    namespace detail {
        // UTF-8 one code point at a time; a byte that begins none is U+FFFD
        SGCL_API void append_utf8(std::string& out, char32_t c) noexcept;

        SGCL_API std::u32string decode_utf8(std::string_view s) noexcept;

        // The columns a prompt takes: its SGR and other CSI sequences none
        SGCL_API int prompt_columns(std::string_view prompt, const function<int(char32_t)>& width) noexcept;

        // The editing of one line: keys in (the bytes of a terminal), the
        // screen out (what to write after each feed), the line at the end.
        // A machine of its own, so that the same code reads on a thread
        // and in a task, and the fuzzer drives it with any bytes
        class LineEditing {
        public:
            enum class Outcome { more, line, end, interrupted };

            SGCL_API LineEditing(std::string_view prompt, int columns, const vector<string>* history,
                        const function<vector<string>(string_view, size_t)>* complete, const function<int(char32_t)>* width) noexcept;

            // The screen of the empty line, before the first key
            SGCL_API std::string start() noexcept;

            void set_columns(int columns) noexcept {
                _columns = columns < 2 ? 2 : columns;
            }

            // One byte of input; what to write in `out`. line: the line is
            // done (line()); end: ^D on an empty line, the end of input;
            // interrupted: ^C
            SGCL_API Outcome feed(unsigned char b, std::string& out) noexcept;

            // The line as UTF-8
            SGCL_API std::string line() const noexcept;

            size_t cursor() const noexcept {
                return _cursor;
            }

            // The longest line taken, in characters: past it a key that adds
            // is a bell, and line_editor::add_history refuses a longer entry
            static constexpr size_t MaxLine = size_t(1) << 16;

        private:
            SGCL_API Outcome _escape_byte(unsigned char b, std::string& out) noexcept;

            // In a paste: the bytes are text until ESC [ 201 ~; a line end
            // in it ends the line (the rest waits for the next read), other
            // controls are dropped, a tab kept
            SGCL_API Outcome _paste_byte(unsigned char b, std::string& out) noexcept;

            // A byte of a paste held, or past MaxPaste dropped with one bell
            // (audit io-slog 14); the bytes of an end marker that was none
            // come here too (final review of P27: "\x1b[201x" again and again
            // grew the text past the bound)
            SGCL_API void _paste_keep(char c, std::string& out) noexcept;

            SGCL_API void _flush_paste(std::string& out) noexcept;

            // The bytes of a paste held until its end or its line end: as
            // many as a line of MaxLine characters can be (four bytes the
            // longest); a paste with no end over an SSH channel no longer
            // grows the memory without a bound
            static constexpr size_t MaxPaste = MaxLine * 4;

        public:
            // The bytes of a paste held (for the tests of the bound)
            size_t paste_held() const noexcept {
                return _paste_text.size();
            }

        private:

            SGCL_API bool _room(size_t n, std::string& out) const noexcept;

            SGCL_API void _insert_text(std::string_view text, std::string& out) noexcept;

            SGCL_API void _insert(char32_t c, std::string& out) noexcept;

            SGCL_API Outcome _move(size_t to, std::string& out) noexcept;

            SGCL_API Outcome _delete_back(size_t n, std::string& out) noexcept;

            SGCL_API Outcome _delete_forward(size_t n, std::string& out) noexcept;

            SGCL_API Outcome _cut(size_t from, size_t to, std::string& out) noexcept;

            SGCL_API Outcome _yank(std::string& out) noexcept;

            SGCL_API Outcome _transpose(std::string& out) noexcept;

            static bool _word_char(char32_t c) noexcept {
                return c != ' ' && c != '\t';
            }

            SGCL_API size_t _word_left() const noexcept;

            SGCL_API size_t _word_right() const noexcept;

            SGCL_API Outcome _history_move(int step, std::string& out) noexcept;

            SGCL_API Outcome _tab(bool again, std::string& out) noexcept;

            SGCL_API Outcome _enter(std::string& out) noexcept;

            // Whether a character of the line is drawn escaped: a C0 or C1
            // control, DEL, a line or paragraph separator, a control of
            // bidirectional text (what escape_controls escapes: ESC, CSI
            // or OSC from a history entry or a completion would set the
            // title or the clipboard, move the cursor, repaint the screen;
            // audit io-slog 14). The line keeps the character; only its
            // drawing is \xHH for each of its bytes. A tab is a space
            static bool _escaped(char32_t c) noexcept {
                return (c < 0x20 && c != '\t') || c == 0x7F || (c >= 0x80 && sgcl::detail::escaped_code_point(c));
            }

            static int _utf8_length(char32_t c) noexcept {
                return c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
            }

            SGCL_API int _columns_of(char32_t c) const noexcept;

            // The screen of the line: the prompt, the part of the line that
            // fits with the cursor in it, the rest of the row cleared, the
            // cursor put back
            SGCL_API void _refresh(std::string& out) noexcept;

            std::string _prompt;
            int _columns;
            int _prompt_columns = 0;
            const vector<string>* _history;
            const function<vector<string>(string_view, size_t)>* _complete;
            const function<int(char32_t)>* _width;
            std::u32string _line;
            std::u32string _draft;
            std::u32string _killed;
            size_t _cursor = 0;
            size_t _offset = 0;
            size_t _history_at = 0;
            std::string _escape;
            std::string _utf8;
            int _utf8_need = 0;
            bool _paste = false;
            std::string _paste_end;
            std::string _paste_text;
            bool _paste_full = false;
            bool _last_tab = false;
            // The line as UTF-8 for the completion and the cursor's byte in
            // it, changed with the line by every edit (a memmove of its tail
            // as the line's), kept only while there is a completion
            std::string _text;
            size_t _text_cursor = 0;
            bool _keep_text = false;
        };

        // What a line editor keeps between its lines: its streams (a
        // terminal's descriptor when it is the program's own), the history,
        // the program's functions, the bytes read past the last line
        struct LineEditorState;   // src/io/line_editor_state.h (the library's alone)

        struct LineEditorAccess;
    }

    // A handle of one word, copies the same editor (its history, its
    // streams)
    class line_editor {
    public:
        // The program's terminal: the standard input and output
        SGCL_API line_editor(const line_editor_options& options = {}) noexcept;

        // A terminal at the other end of two streams (an SSH channel, a
        // pty's master), `columns` wide
        SGCL_API line_editor(const io::reader& in, const io::writer& out, int columns = 80, const line_editor_options& options = {});

        // A line, edited: the text without its end; nullopt at the end of
        // the input (^D on an empty line, the stream's end); the error
        // std::errc::interrupted for ^C, or the stream's. A line that is
        // not empty and is not the last one goes into the history
        SGCL_API expected<optional<string>, error> read_line(string_view prompt = {});

        SGCL_API async::task<expected<optional<string>, error>> async_read_line(const string& prompt = {}) noexcept;

        // The history, oldest first; a line added (as an Enter adds it)
        SGCL_API const vector<string>& history() const noexcept;

        // An entry longer than the longest line the editor takes, 65 536
        // characters (LineEditing::MaxLine), throws std::invalid_argument:
        // Up would make it a line past the limit
        SGCL_API void add_history(const string& line);

        SGCL_API void clear_history() noexcept;

        // The columns of the terminal at the other end of the streams, as
        // it says when it changes (SSH's window-change); the program's own
        // terminal is asked at each read
        SGCL_API void set_columns(int columns) noexcept;

        // The columns the next line is drawn in: those given or set (at
        // least 2, as the drawing takes them); on the program's own
        // terminal, its width at the last read (80 before the first)
        SGCL_API int columns() const noexcept;

        // The same editor: the same state
        SGCL_INLINE_HOT friend bool operator==(const line_editor& a, const line_editor& b) noexcept {
            return a._state == b._state;
        }

    private:
        enum class Plain { no, yes };

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT line_editor(sgcl::detail::FromWord, const tracked_ptr<detail::LineEditorState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LineEditorState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LineEditorState>& _handle_word() const noexcept {
            return _state;
        }



        // The program's terminal in raw mode for the read, bracketed paste
        // asked for; a standard input that is no terminal read as it is
        SGCL_API expected<optional<string>, error> _block_read(std::string_view prompt);

        SGCL_API static async::task<expected<optional<string>, error>> _co_read(io::line_editor self, string prompt) noexcept;

        SGCL_API expected<optional<string>, error> _finish(const detail::LineEditing& editing, detail::LineEditing::Outcome outcome) noexcept;

        SGCL_API expected<size_t, error> _write(const std::string& text);

        // add_history's keeping, for a line read (within MaxLine)
        SGCL_API void _keep_history(const string& line) noexcept;

        // A standard input that is no terminal: the prompt written, a line
        // read to its end as it comes ("\r\n" or "\n"), no history
        SGCL_API expected<optional<string>, error> _plain_line(std::string_view prompt);

        tracked_ptr<detail::LineEditorState> _state;
    };
}
