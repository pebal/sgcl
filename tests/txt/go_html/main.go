// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// Go's golang.org/x/net/html as the oracle of tests/txt/html.cpp: the
// trees it builds of the texts html_document and sanitize_html write. A
// query is a line on standard input, a mode and the text in hex:
//
//	d <hex>  the text parsed as a document
//	r <hex>  the text parsed as a document, rendered by Go and parsed again
//	         (whether Go's own tree comes back from its text)
//	f <hex>  the text parsed as a fragment in the context of a body element
//
// The answer is a line: the tree in html5lib's test format (the dump of
// tests/txt/html.cpp: an element's attributes sorted, a template's
// "content", adjacent texts joined), in hex; or "error <hex message>".
// Built by the test in a module of its own (go.mod written there,
// golang.org/x/net v0.61.0 from the module cache, offline).
package main

import (
	"bufio"
	"bytes"
	"encoding/hex"
	"fmt"
	"os"
	"sort"
	"strings"

	"golang.org/x/net/html"
	"golang.org/x/net/html/atom"
)

func line(b *strings.Builder, depth int) {
	b.WriteString("| ")
	for i := 0; i < depth; i++ {
		b.WriteString("  ")
	}
}

func dump(b *strings.Builder, n *html.Node, depth int) {
	switch n.Type {
	case html.ElementNode:
		line(b, depth)
		b.WriteString("<")
		switch n.Namespace {
		case "svg":
			b.WriteString("svg ")
		case "math":
			b.WriteString("math ")
		}
		b.WriteString(n.Data)
		b.WriteString(">\n")
		type pair struct{ k, v string }
		var attrs []pair
		for _, a := range n.Attr {
			k := a.Key
			if a.Namespace != "" {
				k = a.Namespace + " " + a.Key
			} else if n.Namespace != "" && a.Key == "xmlns" {
				k = "xmlns xmlns"
			}
			attrs = append(attrs, pair{k, a.Val})
		}
		sort.Slice(attrs, func(i, j int) bool {
			if attrs[i].k != attrs[j].k {
				return attrs[i].k < attrs[j].k
			}
			return attrs[i].v < attrs[j].v
		})
		for _, a := range attrs {
			line(b, depth+1)
			b.WriteString(a.k + "=\"" + a.v + "\"\n")
		}
		inner := depth + 1
		if n.Namespace == "" && n.Data == "template" {
			line(b, depth+1)
			b.WriteString("content\n")
			inner = depth + 2
		}
		children(b, n, inner)
	case html.TextNode:
		line(b, depth)
		b.WriteString("\"" + n.Data + "\"\n")
	case html.CommentNode:
		line(b, depth)
		b.WriteString("<!-- " + n.Data + " -->\n")
	case html.DoctypeNode:
		line(b, depth)
		b.WriteString("<!DOCTYPE " + n.Data + ">\n")
	case html.DocumentNode:
		children(b, n, depth)
	}
}

// The children of n, adjacent texts joined into one
func children(b *strings.Builder, n *html.Node, depth int) {
	for c := n.FirstChild; c != nil; c = c.NextSibling {
		if c.Type == html.TextNode {
			text := c.Data
			for c.NextSibling != nil && c.NextSibling.Type == html.TextNode {
				c = c.NextSibling
				text += c.Data
			}
			line(b, depth)
			b.WriteString("\"" + text + "\"\n")
			continue
		}
		dump(b, c, depth)
	}
}

func answer(mode byte, text []byte) (string, error) {
	var b strings.Builder
	switch mode {
	case 'd':
		doc, err := html.Parse(bytes.NewReader(text))
		if err != nil {
			return "", err
		}
		dump(&b, doc, 0)
	case 'r':
		doc, err := html.Parse(bytes.NewReader(text))
		if err != nil {
			return "", err
		}
		var out bytes.Buffer
		if err := html.Render(&out, doc); err != nil {
			return "", err
		}
		again, err := html.Parse(&out)
		if err != nil {
			return "", err
		}
		dump(&b, again, 0)
	case 'f':
		body := &html.Node{Type: html.ElementNode, Data: "body", DataAtom: atom.Body}
		nodes, err := html.ParseFragment(bytes.NewReader(text), body)
		if err != nil {
			return "", err
		}
		root := &html.Node{Type: html.DocumentNode}
		for _, n := range nodes {
			root.AppendChild(n)
		}
		dump(&b, root, 0)
	default:
		return "", fmt.Errorf("unknown mode %q", mode)
	}
	return b.String(), nil
}

func main() {
	in := bufio.NewReaderSize(os.Stdin, 1<<20)
	out := bufio.NewWriter(os.Stdout)
	defer out.Flush()
	for {
		q, err := in.ReadString('\n')
		q = strings.TrimRight(q, "\n")
		if len(q) >= 2 {
			text, herr := hex.DecodeString(q[2:])
			var a string
			if herr == nil {
				a, herr = answer(q[0], text)
			}
			if herr != nil {
				fmt.Fprintf(out, "error %x\n", herr.Error())
			} else {
				fmt.Fprintf(out, "%x\n", a)
			}
		}
		if err != nil {
			break
		}
	}
}
