// Same shape as benchmarks/encoding/mime.cpp: Go's mime and
// http.DetectContentType.
//   mime [op=parse] [count]
// ops: parse (ParseMediaType of a Content-Type with a charset), parse_2231
// (one with RFC 2231 continuations), format (FormatMediaType of a type and
// two parameters), extension (TypeByExtension of a file's extension),
// sniff_html, sniff_png, sniff_text (DetectContentType of 512 bytes of an
// HTML page, a PNG's header and plain text, which is read whole).
// Prints nanoseconds per operation.
package main

import (
	"fmt"
	"mime"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

var sink int

func timed(count int, f func()) float64 {
	for i := 0; i < min(count, 1000); i++ {
		f()
	}
	t0 := time.Now()
	for i := 0; i < count; i++ {
		f()
	}
	return float64(time.Since(t0).Nanoseconds()) / float64(count)
}

func main() {
	op := "parse"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	count := 2000000
	if len(os.Args) > 2 {
		count, _ = strconv.Atoi(os.Args[2])
	}
	html := []byte("<!DOCTYPE html>\n<html><head><title>x</title></head><body>" + strings.Repeat("<p>text</p>", 40) + "</body></html>")[:512]
	png := []byte("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR" + strings.Repeat("\x00", 496))
	text := []byte(strings.Repeat("plain words of a text file, ", 20))[:512]
	var ns float64
	switch op {
	case "parse":
		ns = timed(count, func() {
			t, p, _ := mime.ParseMediaType("text/html; charset=utf-8")
			sink += len(t) + len(p["charset"])
		})
	case "parse_2231":
		ns = timed(count, func() {
			t, p, _ := mime.ParseMediaType("application/x-stuff; title*0*=us-ascii'en'This%20is%20even%20more%20; title*1*=%2A%2A%2Afun%2A%2A%2A%20; title*2=\"isn't it!\"")
			sink += len(t) + len(p["title"])
		})
	case "format":
		ns = timed(count, func() {
			sink += len(mime.FormatMediaType("multipart/form-data", map[string]string{"boundary": "----x0123456789"}))
		})
	case "extension":
		ns = timed(count, func() { sink += len(mime.TypeByExtension(filepath.Ext("photos/IMG_0001.jpg"))) })
	case "sniff_html":
		ns = timed(count, func() { sink += len(http.DetectContentType(html)) })
	case "sniff_png":
		ns = timed(count, func() { sink += len(http.DetectContentType(png)) })
	case "sniff_text":
		ns = timed(count, func() { sink += len(http.DetectContentType(text)) })
	default:
		fmt.Fprintln(os.Stderr, "mime: no op called", op)
		os.Exit(2)
	}
	fmt.Printf("go op=%s count=%d ns/op=%.1f\n", op, count, ns)
}
