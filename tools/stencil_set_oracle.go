// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle of sgcl/txt/stencil_set.h: Go's text/template and
// html/template asked to render the same sets of files. Run it from the
// root of the tree:
//
//     go run tools/stencil_set_oracle.go > tests/txt/stencil_set_tests.h
//
// Where the set differs from Go on purpose, the oracle makes Go give the
// set's answer rather than bending the case: a name is looked up in the
// entry's own defines first (DESIGN 614), where Go keeps one namespace per
// set and a later definition replaces an earlier one. So for each entry the
// files are parsed into a fresh set with the entry last, which is what a
// Go project does when it clones the layout per page. Every case keeps to
// names that Go's one namespace and the set's lookup resolve alike
// otherwise, and another page (a file that is neither the entry nor shared
// and that no file calls by its name) is left out of the entry's Go set. A missing value is never written (Go
// writes "<no value>" and the set nothing), and every case renders in Go.
package main

import (
	"bytes"
	"fmt"
	htmltemplate "html/template"
	"os"
	"sort"
	"strings"
	texttemplate "text/template"
)

func data() map[string]interface{} {
	return map[string]interface{}{
		"name": "ada lovelace",
		"n":    42,
		"html": "<b>\"x\" & 'y'</b>",
		"tags": []interface{}{"one", "two"},
		"user": map[string]interface{}{"first": "ada", "last": "lovelace"},
		"rows": []interface{}{
			map[string]interface{}{"who": "ada", "on": true},
			map[string]interface{}{"who": "bob", "on": false},
		},
	}
}

type file struct{ name, source string }

type setCase struct {
	html    bool
	files   []file
	entries []string
}

var cases = []setCase{
	// a layout, two pages that each define its content, a shared partial
	{false, []file{
		{"layout.txt", `[{{block "title" .}}Untitled{{end}}] {{block "content" .}}nothing{{end}} {{template "_nav.txt" .user}}`},
		{"a.txt", `{{define "content"}}A {{.name}}{{end}}{{template "layout.txt" .}}`},
		{"b.txt", `{{define "content"}}B {{range .tags}}<{{.}}>{{end}}{{end}}{{define "title"}}Bee{{end}}{{template "layout.txt" .}}`},
		{"_nav.txt", `nav:{{template "item" .}}{{define "item"}}({{.first}}){{end}}`},
	}, []string{"a.txt", "b.txt", "layout.txt"}},
	// a page calling a shared define with a row of a range
	{false, []file{
		{"rows.txt", `{{range .rows}}{{template "row" .}};{{end}}`},
		{"_rows.txt", `{{define "row"}}{{.who}}{{if .on}}+{{else}}-{{end}}{{end}}`},
	}, []string{"rows.txt"}},
	// a file called by its name, with and without a value
	{false, []file{
		{"page.txt", `<{{template "part.txt" .user}}|{{template "part.txt"}}>`},
		{"part.txt", `{{with .first}}{{.}}{{else}}none{{end}}`},
	}, []string{"page.txt", "part.txt"}},
	// the same in HTML: the layout, the pages, the partial
	{true, []file{
		{"layout.html", `<title>{{block "title" .}}Untitled{{end}}</title><main>{{block "content" .}}nothing{{end}}</main>{{template "_nav.html" .user}}`},
		{"a.html", `{{define "content"}}<p>{{.html}}</p>{{end}}{{template "layout.html" .}}`},
		{"b.html", `{{define "content"}}<ul>{{range .tags}}<li>{{.}}</li>{{end}}</ul>{{end}}{{define "title"}}B & {{.name}}{{end}}{{template "layout.html" .}}`},
		{"_nav.html", `<nav>{{template "item" .}}</nav>{{define "item"}}<a href="/u/{{.first}}">{{.last}}</a>{{end}}`},
	}, []string{"a.html", "b.html", "layout.html", "_nav.html", "item"}},
	// one partial called in text, an attribute, a URL's query, a script
	{true, []file{
		{"ctx.html", `<p>{{template "_v.html" .html}}</p><a title="{{template "_v.html" .html}}" href="/s?q={{template "_v.html" .html}}">x</a><script>var v = {{template "_v.html" .n}}; var s = {{template "_v.html" .html}};</script>`},
		{"_v.html", `{{.}}`},
	}, []string{"ctx.html"}},
	// a partial of markup called in text and in an attribute's value
	{true, []file{
		{"m.html", `{{template "_b.html" .name}}<div title="{{template "_b.html" .name}}"></div>`},
		{"_b.html", `<b>{{.}}</b>`},
	}, []string{"m.html"}},
}

func funcs() map[string]interface{} {
	return map[string]interface{}{"upper": strings.ToUpper}
}

// A file that is neither the entry nor shared and that no file calls by
// its name is another page: its defines are not the entry's to see, and it
// is left out of the entry's Go set (Go would see them in its one
// namespace, the set does not)
func otherPage(c setCase, f file, entry string) bool {
	if f.name == entry || strings.HasPrefix(f.name, "_") {
		return false
	}
	for _, g := range c.files {
		if strings.Contains(g.source, `{{template "`+f.name+`"`) {
			return false
		}
	}
	return true
}

func render(c setCase, entry string) string {
	var order []file
	last := -1
	for i, f := range c.files {
		if f.name == entry {
			last = i
			continue
		}
		if otherPage(c, f, entry) {
			continue
		}
		order = append(order, f)
	}
	if last < 0 {
		// a shared define: its file last
		for i, f := range c.files {
			if strings.HasPrefix(f.name, "_") && strings.Contains(f.source, `{{define "`+entry+`"}}`) {
				last = i
			}
		}
		order = nil
		for i, f := range c.files {
			if i != last && !otherPage(c, f, entry) {
				order = append(order, f)
			}
		}
	}
	order = append(order, c.files[last])
	var buf bytes.Buffer
	if c.html {
		t := htmltemplate.New("").Funcs(funcs())
		for _, f := range order {
			if _, err := t.New(f.name).Parse(f.source); err != nil {
				fmt.Fprintf(os.Stderr, "go refused %s: %v\n", f.name, err)
				os.Exit(1)
			}
		}
		if err := t.ExecuteTemplate(&buf, entry, data()); err != nil {
			fmt.Fprintf(os.Stderr, "go failed on %s: %v\n", entry, err)
			os.Exit(1)
		}
	} else {
		t := texttemplate.New("").Funcs(funcs())
		for _, f := range order {
			if _, err := t.New(f.name).Parse(f.source); err != nil {
				fmt.Fprintf(os.Stderr, "go refused %s: %v\n", f.name, err)
				os.Exit(1)
			}
		}
		if err := t.ExecuteTemplate(&buf, entry, data()); err != nil {
			fmt.Fprintf(os.Stderr, "go failed on %s: %v\n", entry, err)
			os.Exit(1)
		}
	}
	return buf.String()
}

func cppQuote(s string) string {
	var b strings.Builder
	b.WriteByte('"')
	for i := 0; i < len(s); i++ {
		c := s[i]
		switch c {
		case '"':
			b.WriteString("\\\"")
		case '\\':
			b.WriteString("\\\\")
		case '\n':
			b.WriteString("\\n")
		default:
			b.WriteByte(c)
		}
	}
	b.WriteByte('"')
	return b.String()
}

func main() {
	fmt.Println("//------------------------------------------------------------------------------")
	fmt.Println("// SGCL: a C++20 application platform")
	fmt.Println("// Copyright (c) 2022-2026 Sebastian Nibisz")
	fmt.Println("// SPDX-License-Identifier: Apache-2.0")
	fmt.Println("//------------------------------------------------------------------------------")
	fmt.Println("#pragma once")
	fmt.Println()
	fmt.Println("// Generated by tools/stencil_set_oracle.go: do not edit.")
	fmt.Println("//")
	fmt.Println("// What Go's text/template and html/template write for sets of files, each")
	fmt.Println("// entry rendered over the data tests/txt/stencil_set.cpp builds the same")
	fmt.Println("// way. A case's files are its names and sources, each name followed by")
	fmt.Println("// \\x1f and its source, files parted by \\x1e.")
	fmt.Println()
	fmt.Println("namespace oracle {")
	fmt.Println("    struct SetCase {")
	fmt.Println("        bool html;")
	fmt.Println("        const char* files;")
	fmt.Println("        const char* entry;")
	fmt.Println("        const char* want;")
	fmt.Println("    };")
	fmt.Println()
	fmt.Println("    inline constexpr SetCase GoSetTests[] = {")
	for _, c := range cases {
		sorted := append([]file(nil), c.files...)
		sort.Slice(sorted, func(i, j int) bool { return sorted[i].name < sorted[j].name })
		var parts []string
		for _, f := range sorted {
			parts = append(parts, f.name+"\x1f"+f.source)
		}
		joined := strings.Join(parts, "\x1e")
		for _, e := range c.entries {
			fmt.Printf("        {%v, %s, %s, %s},\n", c.html, strings.ReplaceAll(strings.ReplaceAll(cppQuote(joined), "\x1f", "\\x1f\" \""), "\x1e", "\\x1e\" \""),
				cppQuote(e), cppQuote(render(c, e)))
		}
	}
	fmt.Println("    };")
	fmt.Println("}")
}
