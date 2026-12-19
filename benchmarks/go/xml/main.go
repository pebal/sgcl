// Same shape as benchmarks/encoding/xml.cpp: Go's encoding/xml over the same
// document.
//   xml [op=tokens] [books=5000] [count]
// ops: tokens (Decoder.Token over a bytes.Reader), stream (the same over a
// reader of 4 KB reads), tree (Unmarshal into a node of any elements,
// attributes and chardata: Go has no tree), write (Marshal of those nodes),
// typed (Unmarshal into tagged structs), tokenwrite (the catalog's
// elements, attributes and texts by Encoder.EncodeToken, without the
// declaration and the white space between the elements; the values made
// once; its MB/s are of the text written), typedwrite (Marshal of the
// tagged structs typed reads once), deepread (Unmarshal of a chain of
// `books` records, each inside the one before, into a struct holding a
// pointer to its own type; its bytes are the chain's), deepwrite (Marshal
// of that chain), deepptrs (Unmarshal of the same text into a struct holding
// a slice of pointers to its own type), deepvalues (the same into a struct
// holding a slice of its own type), deepvalueswrite (Marshal of that struct),
// viewwrite (Marshal of a shelf of `books` entries made once from the
// catalog, an id and a slice of four words: the title, the author's names,
// the description; its bytes are the catalog's), viewrecswrite (the same
// with a slice of two structs: the author's names, and the same reversed,
// attributes of an element each).
// Prints nanoseconds per document and megabytes of it per second.
package main

import (
	"bytes"
	"encoding/xml"
	"fmt"
	"io"
	"os"
	"strconv"
	"time"
)

func document(books int) []byte {
	var d bytes.Buffer
	d.WriteString("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<catalog xmlns=\"urn:books\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n")
	for i := 0; i < books; i++ {
		n := strconv.Itoa(i)
		d.WriteString("  <book id=\"b" + n + "\" lang=\"pl\" available=\"true\">\n")
		d.WriteString("    <dc:title>Title number " + n + " &amp; more</dc:title>\n")
		d.WriteString("    <author first=\"Jan\" last=\"Kowalski\"/>\n")
		d.WriteString("    <price currency=\"PLN\">" + strconv.Itoa(10+i%90) + ".99</price>\n")
		d.WriteString("    <description>A book about &lt;things&gt;, number " + n + ", zażółć gęślą jaźń.</description>\n")
		d.WriteString("  </book>\n")
	}
	d.WriteString("</catalog>\n")
	return d.Bytes()
}

// A node of any element: what a program without a schema unmarshals into
type node struct {
	XMLName xml.Name
	Attrs   []xml.Attr `xml:",any,attr"`
	Text    string     `xml:",chardata"`
	Nodes   []node     `xml:",any"`
}

type Book struct {
	ID          string `xml:"id,attr"`
	Lang        string `xml:"lang,attr"`
	Available   bool   `xml:"available,attr"`
	Title       string `xml:"http://purl.org/dc/elements/1.1/ title"`
	Author      struct {
		First string `xml:"first,attr"`
		Last  string `xml:"last,attr"`
	} `xml:"author"`
	Price struct {
		Currency string  `xml:"currency,attr"`
		Amount   float64 `xml:",chardata"`
	} `xml:"price"`
	Description string `xml:"description"`
}

type Catalog struct {
	Books []Book `xml:"book"`
}

// viewwrite: an entry and its words
type Entry struct {
	ID    string   `xml:"id"`
	Words []string `xml:"word"`
}

type Shelf struct {
	XMLName xml.Name `xml:"shelf"`
	Entries []Entry  `xml:"entry"`
}

// viewrecswrite: an entry and its names
type Name struct {
	First string `xml:"first,attr"`
	Last  string `xml:"last,attr"`
}

type REntry struct {
	ID    string `xml:"id"`
	Names []Name `xml:"author"`
}

type RShelf struct {
	XMLName xml.Name `xml:"shelf"`
	Entries []REntry `xml:"entry"`
}

// deepread, deepwrite: records one inside the other
type Chain struct {
	Value int    `xml:"value"`
	Next  *Chain `xml:"next"`
}

// deepptrs, deepvalues: records nesting through a slice, of pointers and of
// records by value
type Nest struct {
	Value int     `xml:"value"`
	Next  []*Nest `xml:"next"`
}

type NestValue struct {
	Value int         `xml:"value"`
	Next  []NestValue `xml:"next"`
}

func chainDocument(n int) []byte {
	var d bytes.Buffer
	d.WriteString("<chain><value>1</value>")
	for i := 1; i < n; i++ {
		d.WriteString("<next><value>1</value>")
	}
	for i := 1; i < n; i++ {
		d.WriteString("</next>")
	}
	d.WriteString("</chain>")
	return d.Bytes()
}

type pieces struct {
	b     []byte
	piece int
}

func (p *pieces) Read(out []byte) (int, error) {
	if len(p.b) == 0 {
		return 0, io.EOF
	}
	n := min(len(out), p.piece, len(p.b))
	copy(out, p.b[:n])
	p.b = p.b[n:]
	return n, nil
}

var sink int

// tokenwrite: the values of a book, made once, and the tokens that do not change
type bookValue struct {
	id                        string
	title, price, description xml.CharData
}

func bookValues(books int) []bookValue {
	vs := make([]bookValue, books)
	for i := range vs {
		n := strconv.Itoa(i)
		vs[i] = bookValue{"b" + n, xml.CharData("Title number " + n + " & more"), xml.CharData(strconv.Itoa(10+i%90) + ".99"),
			xml.CharData("A book about <things>, number " + n + ", zażółć gęślą jaźń.")}
	}
	return vs
}

func name(local string) xml.Name {
	return xml.Name{Local: local}
}

var (
	catalogStart = xml.StartElement{Name: name("catalog"), Attr: []xml.Attr{{Name: name("xmlns"), Value: "urn:books"}, {Name: name("xmlns:dc"), Value: "http://purl.org/dc/elements/1.1/"}}}
	titleStart   = xml.StartElement{Name: name("dc:title")}
	authorStart  = xml.StartElement{Name: name("author"), Attr: []xml.Attr{{Name: name("first"), Value: "Jan"}, {Name: name("last"), Value: "Kowalski"}}}
	priceStart   = xml.StartElement{Name: name("price"), Attr: []xml.Attr{{Name: name("currency"), Value: "PLN"}}}
	descStart    = xml.StartElement{Name: name("description")}
)

// The catalog written token by token: the size of its text
func writeTokens(vs []bookValue) int {
	var buf bytes.Buffer
	e := xml.NewEncoder(&buf)
	e.EncodeToken(catalogStart)
	attrs := []xml.Attr{{Name: name("id")}, {Name: name("lang"), Value: "pl"}, {Name: name("available"), Value: "true"}}
	for _, v := range vs {
		attrs[0].Value = v.id
		e.EncodeToken(xml.StartElement{Name: name("book"), Attr: attrs})
		e.EncodeToken(titleStart)
		e.EncodeToken(v.title)
		e.EncodeToken(titleStart.End())
		e.EncodeToken(authorStart)
		e.EncodeToken(authorStart.End())
		e.EncodeToken(priceStart)
		e.EncodeToken(v.price)
		e.EncodeToken(priceStart.End())
		e.EncodeToken(descStart)
		e.EncodeToken(v.description)
		e.EncodeToken(descStart.End())
		e.EncodeToken(xml.EndElement{Name: name("book")})
	}
	e.EncodeToken(catalogStart.End())
	if err := e.Flush(); err != nil {
		panic(err)
	}
	return buf.Len()
}

func timed(count int, f func()) float64 {
	for i := 0; i < min(count, 3); i++ {
		f()
	}
	t0 := time.Now()
	for i := 0; i < count; i++ {
		f()
	}
	return float64(time.Since(t0).Nanoseconds()) / float64(count)
}

func tokens(r io.Reader) int {
	d := xml.NewDecoder(r)
	n := 0
	for {
		if _, err := d.Token(); err != nil {
			return n
		}
		n++
	}
}

func main() {
	op := "tokens"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	books := 5000
	if len(os.Args) > 2 {
		books, _ = strconv.Atoi(os.Args[2])
	}
	doc := document(books)
	if op == "deepread" || op == "deepwrite" || op == "deepptrs" || op == "deepvalues" || op == "deepvalueswrite" {
		doc = chainDocument(books)
	}
	count := 2_000_000_000/5/len(doc) + 1
	if len(os.Args) > 3 {
		count, _ = strconv.Atoi(os.Args[3])
	}
	var ns float64
	switch op {
	case "tokens":
		ns = timed(count, func() { sink += tokens(bytes.NewReader(doc)) })
	case "stream":
		ns = timed(count, func() { sink += tokens(&pieces{doc, 4096}) })
	case "tree":
		ns = timed(count, func() {
			var n node
			if err := xml.Unmarshal(doc, &n); err != nil {
				panic(err)
			}
			sink += len(n.Nodes)
		})
	case "typed":
		ns = timed(count, func() {
			var c Catalog
			if err := xml.Unmarshal(doc, &c); err != nil {
				panic(err)
			}
			sink += len(c.Books)
		})
	case "typedwrite":
		var c Catalog
		if err := xml.Unmarshal(doc, &c); err != nil {
			panic(err)
		}
		ns = timed(count, func() {
			b, err := xml.Marshal(&c)
			if err != nil {
				panic(err)
			}
			sink += len(b)
		})
	case "viewwrite":
		var c Catalog
		if err := xml.Unmarshal(doc, &c); err != nil {
			panic(err)
		}
		var s Shelf
		for _, b := range c.Books {
			s.Entries = append(s.Entries, Entry{b.ID, []string{b.Title, b.Author.First, b.Author.Last, b.Description}})
		}
		ns = timed(count, func() {
			b, err := xml.Marshal(&s)
			if err != nil {
				panic(err)
			}
			sink += len(b)
		})
	case "viewrecswrite":
		var c Catalog
		if err := xml.Unmarshal(doc, &c); err != nil {
			panic(err)
		}
		var s RShelf
		for _, b := range c.Books {
			s.Entries = append(s.Entries, REntry{b.ID, []Name{{b.Author.First, b.Author.Last}, {b.Author.Last, b.Author.First}}})
		}
		ns = timed(count, func() {
			b, err := xml.Marshal(&s)
			if err != nil {
				panic(err)
			}
			sink += len(b)
		})
	case "deepread":
		ns = timed(count, func() {
			var c Chain
			if err := xml.Unmarshal(doc, &c); err != nil {
				panic(err)
			}
			sink += c.Value
		})
	case "deepptrs":
		ns = timed(count, func() {
			var c Nest
			if err := xml.Unmarshal(doc, &c); err != nil {
				panic(err)
			}
			sink += len(c.Next)
		})
	case "deepvalues":
		ns = timed(count, func() {
			var c NestValue
			if err := xml.Unmarshal(doc, &c); err != nil {
				panic(err)
			}
			sink += len(c.Next)
		})
	case "deepvalueswrite":
		var c NestValue
		if err := xml.Unmarshal(doc, &c); err != nil {
			panic(err)
		}
		ns = timed(count, func() {
			b, err := xml.Marshal(&c)
			if err != nil {
				panic(err)
			}
			sink += len(b)
		})
	case "deepwrite":
		var c Chain
		if err := xml.Unmarshal(doc, &c); err != nil {
			panic(err)
		}
		ns = timed(count, func() {
			b, err := xml.Marshal(&c)
			if err != nil {
				panic(err)
			}
			sink += len(b)
		})
	case "write":
		var n node
		if err := xml.Unmarshal(doc, &n); err != nil {
			panic(err)
		}
		ns = timed(count, func() {
			b, err := xml.Marshal(&n)
			if err != nil {
				panic(err)
			}
			sink += len(b)
		})
	case "tokenwrite":
		vs := bookValues(books)
		ns = timed(count, func() { sink += writeTokens(vs) })
		doc = make([]byte, writeTokens(vs))
	default:
		fmt.Fprintln(os.Stderr, "xml: no op called", op)
		os.Exit(2)
	}
	fmt.Printf("go op=%s books=%d bytes=%d count=%d ns/op=%.0f MB/s=%.0f\n", op, books, len(doc), count, ns, float64(len(doc))/ns*1e3)
}
