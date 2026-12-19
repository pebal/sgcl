// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The baseline of the rules lint (tools/rules_lint_baseline.txt, DESIGN 641) as the compiler plugin
// (tools/rules_lint/rules_lint.cpp, -baseline=) reads it, the standard library alone. The driver's own reader,
// read_baseline of tools/rules_lint.py, reads the same form (its test, case 19, holds the plugin to the driver's
// answers).
#pragma once

#include <cstdio>
#include <map>
#include <string>
#include <string_view>

namespace rules_lint {

// The key of a finding, as a baseline row names it: the code, the file relative to the tree, the text of the
// finding's line with its white space collapsed, tab-separated
inline std::string baselineKey(std::string_view code, std::string_view file, std::string_view text) {
    std::string key;
    key.reserve(code.size() + file.size() + text.size() + 2);
    key.append(code).append(1, '\t').append(file).append(1, '\t').append(text);
    return key;
}

// One line of the baseline file (without its line feed): the key of its entry; false for a line that is no entry
// (empty, a comment beginning with #, fewer than three tab-separated fields). A carriage return at the end is dropped.
// A fourth field, a note naming the row's owner after a tab (`# DESIGN <n>: ...`, DESIGN 1042), is no part of the key
inline bool baselineRow(std::string_view line, std::string& key) {
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line.front() == '#') return false;
    size_t first = line.find('\t');
    if (first == std::string_view::npos) return false;
    size_t second = line.find('\t', first + 1);
    if (second == std::string_view::npos) return false;
    key.assign(line.substr(0, line.find('\t', second + 1)));
    return true;
}

// The entries of a baseline's text, counted: the same row twice is two entries (the same text twice in a file)
inline void baselineEntries(std::string_view text, std::map<std::string, unsigned>& entries) {
    entries.clear();
    std::string key;
    while (!text.empty()) {
        size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
        if (baselineRow(line, key)) ++entries[key];
    }
}

// The baseline file read and counted; false when it cannot be read
inline bool readBaseline(const std::string& path, std::map<std::string, unsigned>& entries) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string text;
    char buffer[1 << 16];
    size_t n;
    while ((n = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, n);
    bool ok = !std::ferror(f);
    std::fclose(f);
    if (ok) baselineEntries(text, entries);
    return ok;
}

}  // namespace rules_lint
