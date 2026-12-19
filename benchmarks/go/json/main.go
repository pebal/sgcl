// Same shape as benchmarks/encoding/json.cpp: JSON and CSV of Go's
// encoding packages over the same texts.
//   json [op=parse] [corpus=twitter] [seconds=2]
// ops: parse (json/v2 Unmarshal into any), parse1 (v1), write (v2 Marshal
// of the any), pretty (with an indent of two), tokens (jsontext
// ReadToken), skip (jsontext.Value.IsValid); typed and stringify (v2 of a
// slice of structs, corpus = the count of records), typeddeep and
// stringifydeep (v2 of a link of corpus records, default 250, each in the
// list of the one above), typedmap (v2 Unmarshal
// into a []map[string]int64 of that many objects of 8 keys), stringifymap
// (v2 Marshal with Deterministic(true) of a map[string]int64 of corpus
// entries, keys "k" and seven digits), stringifymapcode (the same, keys of
// a type with MarshalText giving those texts), stringifynames (v2 Marshal of a
// struct of a []string of corpus names, default 1000), stringifynamesview (the
// same names, each a sizedName whose MarshalJSON gives its length),
// stringifypairs (v2 Marshal of a struct of a [][2]any of corpus pairs of
// such a name and its number),
// stringifynumbers and stringifynumbersview (the same over a []int64, each a
// nextInt whose MarshalJSON gives it plus one), stringifyrows (v2 Marshal of a slice
// of corpus records of plain members alone, stringify's without the tags),
// typedmixed (v2 Unmarshal of a slice of corpus structs, each with four
// ids, a map of four attributes and four pointers to leaves; the set of ids
// a slice here), typedseq (v2 Unmarshal of a link of
// 20 structs, each behind the pointer of the one above, the innermost
// holding 1000 records; the corpus, vector, deque or list on the C++ side,
// names no difference here), csv, csvtyped (with
// strconv per field), csvwrite (the same records as CSV), tokenwrite (the
// same records written token by token, jsontext.Encoder.WriteToken; corpus
// = the count of records) and csvstream (csv
// over a bytes.Reader whose WriteTo is hidden, as the C++ side's stream of
// its own, 4 KB a read); load (the
// corpus written to a file once, os.ReadFile and v2 Unmarshal into any),
// save (Marshal of the any, a new line, os.WriteFile), stream (v2
// UnmarshalRead from a bytes.Reader whose WriteTo is hidden) and fields (twitter's
// statuses: numbers, a boolean and a text read with a fallback where the
// kind differs), walk (every value of the any by an explicit stack: a
// number asInt(0) and the float, a string's length, a boolean, a key's
// length)
// letgo (the C++ side's let-go loops: `n` holders, the corpus naming them,
// each made, given its input and dropped mid-work: csvread a csv.Reader of
// a record of a field of 1 MiB, csvwrite a csv.Writer over a bytes.Buffer
// given 1 MB of records never flushed, jsonread a jsontext.Decoder of an
// object of 100 000 keys dropped with every key read, jsonwrite a jsontext.Encoder
// over a bytes.Buffer given 1 MB of strings, xmlread an xml.Decoder of <r>
// and a comment of 1 MiB dropped after it, xmlwrite an xml.Encoder over a
// bytes.Buffer given 1 MB of texts never flushed; csvflushed, jsonflushed
// and xmlflushed the writers of 40 KB into io.Discard, flushed; jsondeep a
// jsontext.Encoder of 10 000 arrays open into io.Discard (its limit); xmldeep an
// xml.Encoder of 1 000 elements open, names of 4 000 characters, flushed at
// each; xmlattrs one StartElement of 10 000 attributes; prints the time a
// holder, the collections and the collector's CPU over the loop, the
// process's CPU and its peak resident memory)
// qpencode and qpdecode (mime/quotedprintable's Writer over a bytes.Buffer,
// given `corpus` KiB of text in pieces of 8 KiB and closed, and its Reader
// over that text encoded, read in pieces of 8 KiB; the text as the C++ side
// makes it)
// A corpus is ~/Programming/oracles/nativejson/<corpus>.json, or
// "strings", "deep" or "small" (a document of 100 bytes), made here as
// the C++ side makes them.
// Prints nanoseconds per call and megabytes of text per second.
package main

import (
	"bytes"
	"encoding/csv"
	"encoding/json"
	"encoding/json/jsontext"
	jsonv2 "encoding/json/v2"
	"encoding/xml"
	"fmt"
	"io"
	"math"
	"mime/quotedprintable"
	"os"
	"path/filepath"
	"runtime"
	"runtime/metrics"
	"strconv"
	"strings"
	"syscall"
	"time"
)

var sink int

type record struct {
	ID     int64    `json:"id"`
	Name   string   `json:"name"`
	Email  string   `json:"email"`
	Score  float64  `json:"score"`
	Active bool     `json:"active"`
	Tags   []string `json:"tags"`
}

// stringifynames' record and stringifynamesview's name: its MarshalJSON
// gives its length, the program's code an element as the C++ side's
// value form
type namesBag struct {
	Names []string `json:"names"`
}

type sizedName string

func (s sizedName) MarshalJSON() ([]byte, error) {
	return strconv.AppendInt(nil, int64(len(s)), 10), nil
}

type sizedBag struct {
	Names []sizedName `json:"names"`
}

// stringifynumbers' record and stringifynumbersview's number: its
// MarshalJSON gives the number plus one
// stringifypairs' record: each pair a name and its number, written as an
// array of two as the C++ side writes a std::pair
type pairsBag struct {
	Pairs [][2]any `json:"pairs"`
}

type numbersBag struct {
	Numbers []int64 `json:"numbers"`
}

type nextInt int64

func (v nextInt) MarshalJSON() ([]byte, error) {
	return strconv.AppendInt(nil, int64(v)+1, 10), nil
}

type nextBag struct {
	Numbers []nextInt `json:"numbers"`
}

// stringifyrows' record: stringify's without the tags
type rowRecord struct {
	ID     int64   `json:"id"`
	Name   string  `json:"name"`
	Email  string  `json:"email"`
	Score  float64 `json:"score"`
	Active bool    `json:"active"`
}

// typeddeep's record: in the list of the one above it
type link struct {
	Value int64   `json:"value"`
	Next  []*link `json:"next"`
}

func links(n int) *link {
	var head *link
	for i := n - 1; i >= 0; i-- {
		l := &link{Value: int64(i), Next: []*link{}}
		if head != nil {
			l.Next = append(l.Next, head)
		}
		head = l
	}
	return head
}

// typedseq's link: behind the pointer of the one above, the innermost
// holding the records
type seqLink struct {
	Next  *seqLink `json:"next"`
	Items []record `json:"items"`
}

func seqLinks() *seqLink {
	var head *seqLink
	for i := 0; i < 20; i++ {
		l := &seqLink{Next: head, Items: []record{}}
		if head == nil {
			l.Items = records(1000)
		}
		head = l
	}
	return head
}

// stringifymap's map: n entries, keys "k" and seven digits
func keyMap(n int) map[string]int64 {
	m := make(map[string]int64, n)
	for i := 0; i < n; i++ {
		m[fmt.Sprintf("k%07d", (i*7919)%10000000)] = int64(i)
	}
	return m
}

// stringifymapcode's key: the same text by its own MarshalText
type codeKey struct{ n int }

func (k codeKey) MarshalText() ([]byte, error) {
	return []byte(fmt.Sprintf("k%07d", k.n)), nil
}

func (k *codeKey) UnmarshalText(b []byte) error {
	n, err := strconv.Atoi(string(b[1:]))
	k.n = n
	return err
}

func codeKeyMap(n int) map[codeKey]int64 {
	m := make(map[codeKey]int64, n)
	for i := 0; i < n; i++ {
		m[codeKey{(i * 7919) % 10000000}] = int64(i)
	}
	return m
}

func records(n int) []record {
	out := make([]record, n)
	for i := range out {
		out[i] = record{ID: int64(i * 7919), Name: "user " + strconv.Itoa(i), Email: "user" + strconv.Itoa(i) + "@example.com",
			Score: float64(i%1000) / 8.0, Active: i%3 == 0, Tags: []string{"t" + strconv.Itoa(i%5), "group, " + strconv.Itoa(i%11)}}
	}
	return out
}

func csvText(rs []record) []byte {
	var sb strings.Builder
	sb.WriteString("id,name,email,score,active\n")
	for _, r := range rs {
		b, _ := jsonv2.Marshal(r.Score)
		sb.WriteString(strconv.FormatInt(r.ID, 10) + "," + r.Name + "," + r.Email + "," + string(b) + "," + strconv.FormatBool(r.Active) + "\n")
	}
	return []byte(sb.String())
}

// typedmap's text: n objects of 8 keys, k0 to k7, the values i to i + 7
// typedmixed's record: bench_json's mixed_record, its set of ids a slice
type mixedLeaf struct {
	Value int64  `json:"value"`
	Name  string `json:"name"`
}

type mixedRecord struct {
	ID    int64            `json:"id"`
	IDs   []int64          `json:"ids"`
	Attrs map[string]int64 `json:"attrs"`
	Kids  []*mixedLeaf     `json:"kids"`
}

func mixedRecords(n int) []mixedRecord {
	out := make([]mixedRecord, n)
	for i := range out {
		r := mixedRecord{ID: int64(i), Attrs: map[string]int64{}}
		for k := 0; k < 4; k++ {
			r.IDs = append(r.IDs, int64(i*4+k))
			r.Attrs["a"+strconv.Itoa(k)] = int64(i + k)
			r.Kids = append(r.Kids, &mixedLeaf{Value: int64(i*4 + k), Name: "kid " + strconv.Itoa(k)})
		}
		out[i] = r
	}
	return out
}

func mapText(n int) []byte {
	var sb strings.Builder
	sb.WriteByte('[')
	for i := 0; i < n; i++ {
		if i > 0 {
			sb.WriteByte(',')
		}
		sb.WriteByte('{')
		for k := 0; k < 8; k++ {
			if k > 0 {
				sb.WriteByte(',')
			}
			sb.WriteString("\"k" + strconv.Itoa(k) + "\":" + strconv.Itoa(i+k))
		}
		sb.WriteByte('}')
	}
	sb.WriteByte(']')
	return []byte(sb.String())
}

func corpus(name string) []byte {
	if name == "strings" {
		var sb strings.Builder
		sb.WriteByte('[')
		for i := 0; i < 2000; i++ {
			if i > 0 {
				sb.WriteByte(',')
			}
			sb.WriteByte('"')
			sb.WriteString(strings.Repeat(string(rune('a'+i%26)), 200+i%800))
			sb.WriteString("\\n")
			sb.WriteString(strings.Repeat("q", 100))
			sb.WriteByte('"')
		}
		sb.WriteByte(']')
		return []byte(sb.String())
	}
	if name == "small" {
		return []byte(`{"id":12345,"name":"Ada Lovelace","email":"ada@example.com","score":98.5,"active":true,"tags":["x"]}`)
	}
	if name == "deep" {
		var sb strings.Builder
		sb.WriteByte('[')
		for i := 0; i < 400; i++ {
			if i > 0 {
				sb.WriteByte(',')
			}
			depth := 1 + i*37%128
			sb.WriteString(strings.Repeat("[", depth))
			sb.WriteString(strconv.Itoa(i))
			sb.WriteString(strings.Repeat("]", depth))
		}
		sb.WriteByte(']')
		return []byte(sb.String())
	}
	home, _ := os.UserHomeDir()
	data, err := os.ReadFile(filepath.Join(home, "Programming", "oracles", "nativejson", name+".json"))
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	return data
}

// A number of the any as an int64 when it is one exactly, else the fallback
func asInt(v any, fallback int64) int64 {
	if f, ok := v.(float64); ok && f == math.Trunc(f) && f >= -9.223372036854775808e18 && f < 9.223372036854775808e18 {
		return int64(f)
	}
	return fallback
}

func asUint(v any, fallback uint64) uint64 {
	if f, ok := v.(float64); ok && f == math.Trunc(f) && f >= 0 && f < 1.8446744073709551616e19 {
		return uint64(f)
	}
	return fallback
}

func asFloat(v any, fallback float64) float64 {
	if f, ok := v.(float64); ok {
		return f
	}
	return fallback
}

func asBool(v any, fallback bool) bool {
	if b, ok := v.(bool); ok {
		return b
	}
	return fallback
}

func asString(v any, fallback string) string {
	if s, ok := v.(string); ok {
		return s
	}
	return fallback
}

func member(v any, key string) any {
	if m, ok := v.(map[string]any); ok {
		return m[key]
	}
	return nil
}

// Calls of f for about `seconds`, after one call not timed
// qpencode's text: lines of 60 characters, every eleventh byte the two bytes
// of é (U+00E9), kib KiB in all
func qpText(kib int) []byte {
	t := make([]byte, 0, kib<<10+4)
	column := 0
	for k := 0; len(t) < kib<<10; k++ {
		if column == 60 {
			t = append(t, '\r', '\n')
			column = 0
		} else if k%11 == 10 {
			t = append(t, 0xc3, 0xa9)
			column += 2
		} else {
			t = append(t, byte('a'+k%26))
			column++
		}
	}
	return t[:kib<<10]
}

func timed(seconds float64, f func()) (float64, int) {
	f()
	t0 := time.Now()
	count := 0
	for {
		f()
		count++
		if time.Since(t0).Seconds() >= seconds {
			break
		}
	}
	return float64(time.Since(t0).Nanoseconds()) / float64(count), count
}

func main() {
	op, name, seconds := "parse", "twitter", 2.0
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	if len(os.Args) > 2 {
		name = os.Args[2]
	}
	if len(os.Args) > 3 {
		seconds, _ = strconv.ParseFloat(os.Args[3], 64)
	}
	if op == "letgo" {
		holders := 200
		if len(os.Args) > 3 {
			holders, _ = strconv.Atoi(os.Args[3])
		}
		os.Exit(letGo(name, holders))
	}
	var data []byte
	n, _ := strconv.Atoi(name)
	if n == 0 {
		n = 10000
	}
	switch op {
	case "typed", "stringify", "tokenwrite", "stringifyrows":
		data, _ = jsonv2.Marshal(records(n))
	case "typeddeep", "stringifydeep":
		if name == "twitter" {
			n = 250
		}
		data, _ = jsonv2.Marshal(links(n))
	case "typedmap":
		data = mapText(n)
	case "typedmixed":
		data, _ = jsonv2.Marshal(mixedRecords(n))
	case "stringifymap", "stringifymapcode":
		n, _ = strconv.Atoi(name)
		if n == 0 {
			n = 1000
		}
		data, _ = jsonv2.Marshal(keyMap(n), jsonv2.Deterministic(true))
	case "typedseq":
		data, _ = jsonv2.Marshal(seqLinks())
	case "stringifynames", "stringifynamesview", "stringifypairs", "stringifynumbers", "stringifynumbersview":
		// made by the op itself, its count the corpus
	case "csv", "csvtyped", "csvwrite", "csvstream":
		data = csvText(records(n))
	case "qpencode", "qpdecode":
		kib, _ := strconv.Atoi(name)
		if kib == 0 {
			kib = 1024
		}
		data = qpText(kib)
	default:
		data = corpus(name)
	}
	var ns float64
	var count int
	switch op {
	case "typed":
		ns, count = timed(seconds, func() {
			var v []record
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			sink += len(v)
		})
	case "typeddeep":
		ns, count = timed(seconds, func() {
			var v link
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			sink += int(v.Value)
		})
	case "stringifydeep":
		l := links(n)
		ns, count = timed(seconds, func() {
			b, _ := jsonv2.Marshal(l)
			sink += len(b)
		})
	case "stringifymap":
		m := keyMap(n)
		ns, count = timed(seconds, func() {
			b, _ := jsonv2.Marshal(m, jsonv2.Deterministic(true))
			sink += len(b)
		})
	case "stringifymapcode":
		m := codeKeyMap(n)
		if b, _ := jsonv2.Marshal(m, jsonv2.Deterministic(true)); !bytes.Equal(b, data) {
			panic("stringifymapcode: not stringifymap's text")
		}
		ns, count = timed(seconds, func() {
			b, _ := jsonv2.Marshal(m, jsonv2.Deterministic(true))
			sink += len(b)
		})
	case "typedseq":
		ns, count = timed(seconds, func() {
			var v seqLink
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			if v.Next != nil {
				sink++
			}
		})
	case "typedmixed":
		var check []mixedRecord
		if err := jsonv2.Unmarshal(data, &check); err != nil || len(check) != n || len(check[n-1].IDs) != 4 || len(check[n-1].Attrs) != 4 || len(check[n-1].Kids) != 4 {
			panic("typedmixed: not n records of four ids, attributes and kids")
		}
		ns, count = timed(seconds, func() {
			var v []mixedRecord
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			sink += len(v)
		})
	case "typedmap":
		ns, count = timed(seconds, func() {
			var v []map[string]int64
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			sink += len(v)
		})
	case "stringifyrows":
		rows := make([]rowRecord, 0, n)
		for _, r := range records(n) {
			rows = append(rows, rowRecord{ID: r.ID, Name: r.Name, Email: r.Email, Score: r.Score, Active: r.Active})
		}
		data, _ = jsonv2.Marshal(rows)
		ns, count = timed(seconds, func() {
			b, _ := jsonv2.Marshal(rows)
			sink += len(b)
		})
	case "stringifynames", "stringifynamesview":
		m, _ := strconv.Atoi(name)
		if m == 0 {
			m = 1000
		}
		if op == "stringifynames" {
			b := namesBag{}
			for i := 0; i < m; i++ {
				b.Names = append(b.Names, "name-of-the-element-"+strconv.Itoa(1000000+i))
			}
			data, _ = jsonv2.Marshal(b)
			ns, count = timed(seconds, func() {
				out, _ := jsonv2.Marshal(b)
				sink += len(out)
			})
		} else {
			b := sizedBag{}
			for i := 0; i < m; i++ {
				b.Names = append(b.Names, sizedName("name-of-the-element-"+strconv.Itoa(1000000+i)))
			}
			data, _ = jsonv2.Marshal(b)
			ns, count = timed(seconds, func() {
				out, _ := jsonv2.Marshal(b)
				sink += len(out)
			})
		}
	case "stringifypairs":
		m, _ := strconv.Atoi(name)
		if m == 0 {
			m = 1000
		}
		b := pairsBag{}
		for i := 0; i < m; i++ {
			b.Pairs = append(b.Pairs, [2]any{"name-of-the-element-" + strconv.Itoa(1000000+i), int64(i)})
		}
		data, _ = jsonv2.Marshal(b)
		ns, count = timed(seconds, func() {
			out, _ := jsonv2.Marshal(b)
			sink += len(out)
		})
	case "stringifynumbers", "stringifynumbersview":
		m, _ := strconv.Atoi(name)
		if m == 0 {
			m = 1000
		}
		if op == "stringifynumbers" {
			b := numbersBag{}
			for i := 0; i < m; i++ {
				b.Numbers = append(b.Numbers, int64(1000000+i*7919))
			}
			data, _ = jsonv2.Marshal(b)
			ns, count = timed(seconds, func() {
				out, _ := jsonv2.Marshal(b)
				sink += len(out)
			})
		} else {
			b := nextBag{}
			for i := 0; i < m; i++ {
				b.Numbers = append(b.Numbers, nextInt(1000000+i*7919))
			}
			data, _ = jsonv2.Marshal(b)
			ns, count = timed(seconds, func() {
				out, _ := jsonv2.Marshal(b)
				sink += len(out)
			})
		}
	case "stringify":
		rs := records(n)
		ns, count = timed(seconds, func() {
			b, _ := jsonv2.Marshal(rs)
			sink += len(b)
		})
	case "csv":
		ns, count = timed(seconds, func() {
			r := csv.NewReader(bytes.NewReader(data))
			for {
				rec, err := r.Read()
				if err == io.EOF {
					break
				}
				sink += len(rec)
			}
		})
	case "csvstream":
		// the reader's WriteTo hidden, as the C++ side's stream of its own
		ns, count = timed(seconds, func() {
			r := csv.NewReader(struct{ io.Reader }{bytes.NewReader(data)})
			for {
				rec, err := r.Read()
				if err == io.EOF {
					break
				}
				sink += len(rec)
			}
		})
	case "csvtyped":
		ns, count = timed(seconds, func() {
			r := csv.NewReader(bytes.NewReader(data))
			r.Read()
			for {
				rec, err := r.Read()
				if err == io.EOF {
					break
				}
				var x struct {
					id     int64
					name   string
					email  string
					score  float64
					active bool
				}
				x.id, _ = strconv.ParseInt(rec[0], 10, 64)
				x.name = rec[1]
				x.email = rec[2]
				x.score, _ = strconv.ParseFloat(rec[3], 64)
				x.active, _ = strconv.ParseBool(rec[4])
				sink += int(x.id)
			}
		})
	case "tokenwrite":
		rs := records(n)
		data = append(data, '\n') // the encoder's line ending after the value
		ns, count = timed(seconds, func() {
			var buf bytes.Buffer
			e := jsontext.NewEncoder(&buf)
			e.WriteToken(jsontext.BeginArray)
			for _, r := range rs {
				e.WriteToken(jsontext.BeginObject)
				e.WriteToken(jsontext.String("id"))
				e.WriteToken(jsontext.Int(r.ID))
				e.WriteToken(jsontext.String("name"))
				e.WriteToken(jsontext.String(r.Name))
				e.WriteToken(jsontext.String("email"))
				e.WriteToken(jsontext.String(r.Email))
				e.WriteToken(jsontext.String("score"))
				e.WriteToken(jsontext.Float(r.Score))
				e.WriteToken(jsontext.String("active"))
				e.WriteToken(jsontext.Bool(r.Active))
				e.WriteToken(jsontext.String("tags"))
				e.WriteToken(jsontext.BeginArray)
				for _, t := range r.Tags {
					e.WriteToken(jsontext.String(t))
				}
				e.WriteToken(jsontext.EndArray)
				e.WriteToken(jsontext.EndObject)
			}
			if err := e.WriteToken(jsontext.EndArray); err != nil {
				panic(err)
			}
			sink += buf.Len()
		})
	case "csvwrite":
		rs := records(n)
		rows := make([][]string, len(rs))
		for i, r := range rs {
			b, _ := jsonv2.Marshal(r.Score)
			rows[i] = []string{strconv.FormatInt(r.ID, 10), r.Name, r.Email, string(b), strconv.FormatBool(r.Active)}
		}
		ns, count = timed(seconds, func() {
			var buf bytes.Buffer
			w := csv.NewWriter(&buf)
			for _, r := range rows {
				w.Write(r)
			}
			w.Flush()
			sink += buf.Len()
		})
	case "parse":
		ns, count = timed(seconds, func() {
			var v any
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			sink++
		})
	case "stream":
		// the reader's WriteTo hidden, as the C++ side's stream of its own
		ns, count = timed(seconds, func() {
			var v any
			if err := jsonv2.UnmarshalRead(struct{ io.Reader }{bytes.NewReader(data)}, &v); err != nil {
				panic(err)
			}
			sink++
		})
	case "parse1":
		ns, count = timed(seconds, func() {
			var v any
			if err := json.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			sink++
		})
	case "write", "pretty":
		var v any
		if err := jsonv2.Unmarshal(data, &v); err != nil {
			panic(err)
		}
		ns, count = timed(seconds, func() {
			var b []byte
			if op == "pretty" {
				b, _ = jsonv2.Marshal(v, jsontext.WithIndent("  "))
			} else {
				b, _ = jsonv2.Marshal(v)
			}
			sink += len(b)
		})
	case "tokens":
		ns, count = timed(seconds, func() {
			d := jsontext.NewDecoder(bytes.NewReader(data))
			for {
				t, err := d.ReadToken()
				if err == io.EOF {
					break
				}
				if err != nil {
					panic(err)
				}
				sink += int(t.Kind())
			}
		})
	case "load", "save":
		path := filepath.Join(os.TempDir(), "sgcl-bench-json-go-"+strconv.Itoa(os.Getpid())+".json")
		if err := os.WriteFile(path, append(append([]byte{}, data...), '\n'), 0o644); err != nil {
			panic(err)
		}
		if op == "load" {
			ns, count = timed(seconds, func() {
				b, err := os.ReadFile(path)
				if err != nil {
					panic(err)
				}
				var v any
				if err := jsonv2.Unmarshal(b, &v); err != nil {
					panic(err)
				}
				sink++
			})
		} else {
			var v any
			if err := jsonv2.Unmarshal(data, &v); err != nil {
				panic(err)
			}
			ns, count = timed(seconds, func() {
				b, _ := jsonv2.Marshal(v)
				b = append(b, '\n')
				if err := os.WriteFile(path, b, 0o644); err != nil {
					panic(err)
				}
				sink++
			})
		}
		os.Remove(path)
	case "fields":
		var v any
		if err := jsonv2.Unmarshal(data, &v); err != nil {
			panic(err)
		}
		statuses, _ := member(v, "statuses").([]any)
		ns, count = timed(seconds, func() {
			var n uint64
			for _, s := range statuses {
				n += uint64(asInt(member(s, "retweet_count"), 0)) + uint64(asInt(member(member(s, "user"), "followers_count"), 0))
				n += asUint(member(s, "id"), 0) & 0xff
				if asBool(member(s, "favorited"), false) {
					n++
				}
				n += uint64(len(asString(member(s, "text"), "-")))
				n += uint64(asFloat(member(member(s, "user"), "utc_offset"), 0))
			}
			sink += int(n)
		})
	case "walk":
		var v any
		if err := jsonv2.Unmarshal(data, &v); err != nil {
			panic(err)
		}
		ns, count = timed(seconds, func() {
			var n uint64
			stack := []any{v}
			for len(stack) > 0 {
				x := stack[len(stack)-1]
				stack = stack[:len(stack)-1]
				switch t := x.(type) {
				case float64:
					n += uint64(asInt(t, 0)) + uint64(t)
				case string:
					n += uint64(len(t))
				case bool:
					if t {
						n++
					}
				case []any:
					stack = append(stack, t...)
				case map[string]any:
					for k, e := range t {
						n += uint64(len(k))
						stack = append(stack, e)
					}
				}
			}
			sink += int(n)
		})
	case "skip":
		ns, count = timed(seconds, func() {
			if jsontext.Value(data).IsValid() {
				sink++
			}
		})
	case "qpencode":
		const piece = 8192
		ns, count = timed(seconds, func() {
			var out bytes.Buffer
			w := quotedprintable.NewWriter(&out)
			for at := 0; at < len(data); at += piece {
				w.Write(data[at:min(at+piece, len(data))])
			}
			w.Close()
			sink += out.Len()
		})
	case "qpdecode":
		const piece = 8192
		var enc bytes.Buffer
		w := quotedprintable.NewWriter(&enc)
		w.Write(data)
		w.Close()
		encoded := enc.Bytes()
		buf := make([]byte, piece)
		ns, count = timed(seconds, func() {
			r := quotedprintable.NewReader(struct{ io.Reader }{bytes.NewReader(encoded)})
			got := 0
			for {
				k, err := r.Read(buf)
				got += k
				if err == io.EOF {
					break
				}
				if err != nil {
					panic(err)
				}
			}
			if got != len(data) {
				fmt.Fprintln(os.Stderr, "json: qpdecode read", got, "bytes of", len(data))
				os.Exit(1)
			}
			sink += got
		})
	default:
		fmt.Fprintln(os.Stderr, "json: no op called", op)
		os.Exit(2)
	}
	fmt.Printf("go op=%s corpus=%s count=%d ns/op=%.0f MB/s=%.0f\n", op, name, count, ns, float64(len(data))/ns*1e3)
}

// The let-go loops (letgo above): one holder warms the paths, then n
func letGoLoop(kind string, n int, one func()) int {
	one()
	var m0, m1 runtime.MemStats
	runtime.ReadMemStats(&m0)
	gc := []metrics.Sample{{Name: "/cpu/classes/gc/total:cpu-seconds"}}
	metrics.Read(gc)
	gc0 := gc[0].Value.Float64()
	var u0, u1 syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &u0)
	t0 := time.Now()
	for i := 0; i < n; i++ {
		one()
	}
	wall := time.Since(t0)
	syscall.Getrusage(syscall.RUSAGE_SELF, &u1)
	runtime.ReadMemStats(&m1)
	metrics.Read(gc)
	cpu := func(u syscall.Rusage) float64 {
		return float64(u.Utime.Sec+u.Stime.Sec) + float64(u.Utime.Usec+u.Stime.Usec)/1e6
	}
	fmt.Printf("go op=letgo corpus=%s n=%d ns/op=%.0f cycles=%d gc_cpu_s=%.4f cpu_s=%.4f maxrss=%d sink=%d\n", kind, n,
		float64(wall.Nanoseconds())/float64(n), m1.NumGC-m0.NumGC, gc[0].Value.Float64()-gc0, cpu(u1)-cpu(u0), u1.Maxrss, sink)
	return 0
}

func letGo(kind string, n int) int {
	v := strings.Repeat("x", 100)
	switch kind {
	case "csvread":
		text := "a,b\n1," + strings.Repeat("x", 1<<20) + "\n"
		return letGoLoop(kind, n, func() {
			r := csv.NewReader(strings.NewReader(text))
			if _, err := r.Read(); err == nil {
				if rec, err := r.Read(); err == nil {
					a, _ := strconv.Atoi(rec[0])
					sink += a
				}
			}
		})
	case "csvwrite":
		return letGoLoop(kind, n, func() {
			var b bytes.Buffer
			w := csv.NewWriter(&b)
			for k := 0; k < (1<<20)/101; k++ {
				w.Write([]string{v})
			}
			sink++
		})
	case "jsonread":
		var t strings.Builder
		t.WriteString("{")
		for i := 0; i < 100000; i++ {
			if i > 0 {
				t.WriteString(",")
			}
			fmt.Fprintf(&t, "\"k%07d\":1", i)
		}
		t.WriteString("}")
		text := t.String()
		return letGoLoop(kind, n, func() {
			d := jsontext.NewDecoder(strings.NewReader(text))
			for k := 0; k < 1+2*100000; k++ {
				if _, err := d.ReadToken(); err != nil {
					break
				}
				sink++
			}
		})
	case "jsonwrite":
		return letGoLoop(kind, n, func() {
			var b bytes.Buffer
			e := jsontext.NewEncoder(&b)
			e.WriteToken(jsontext.BeginArray)
			for k := 0; k < (1<<20)/103; k++ {
				e.WriteToken(jsontext.String(v))
			}
			e.WriteToken(jsontext.EndArray)
			sink++
		})
	case "xmlread":
		text := "<r><!--" + strings.Repeat("x", 1<<20) + "--></r>"
		return letGoLoop(kind, n, func() {
			d := xml.NewDecoder(strings.NewReader(text))
			for k := 0; k < 2; k++ {
				tok, err := d.RawToken()
				if err != nil {
					break
				}
				if c, ok := tok.(xml.Comment); ok {
					sink += len(c)
				}
			}
		})
	case "xmlwrite":
		return letGoLoop(kind, n, func() {
			var b bytes.Buffer
			e := xml.NewEncoder(&b)
			e.EncodeToken(xml.StartElement{Name: xml.Name{Local: "e"}})
			for k := 0; k < (1<<20)/100; k++ {
				e.EncodeToken(xml.CharData(v))
			}
			e.EncodeToken(xml.EndElement{Name: xml.Name{Local: "e"}})
			sink++
		})
	}
	switch kind {
	case "csvflushed":
		return letGoLoop(kind, n, func() {
			w := csv.NewWriter(io.Discard)
			for k := 0; k < 40000/101; k++ {
				w.Write([]string{v})
			}
			w.Flush()
			sink++
		})
	case "jsonflushed":
		return letGoLoop(kind, n, func() {
			e := jsontext.NewEncoder(io.Discard)
			e.WriteToken(jsontext.BeginArray)
			for k := 0; k < 40000/103; k++ {
				e.WriteToken(jsontext.String(v))
			}
			e.WriteToken(jsontext.EndArray)
			sink++
		})
	case "xmlflushed":
		return letGoLoop(kind, n, func() {
			e := xml.NewEncoder(io.Discard)
			e.EncodeToken(xml.StartElement{Name: xml.Name{Local: "e"}})
			for k := 0; k < 40000/100; k++ {
				e.EncodeToken(xml.CharData(v))
			}
			e.EncodeToken(xml.EndElement{Name: xml.Name{Local: "e"}})
			e.Flush()
			sink++
		})
	case "jsondeep":
		// jsontext refuses a level past 10 000 ("exceeded max depth"), which
		// its documentation does not state: its side opens 10 000 levels of
		// the C++ side's 100 000, a tenth of the work, and checks that each
		// was taken
		return letGoLoop(kind, n, func() {
			e := jsontext.NewEncoder(io.Discard)
			for k := 0; k < 10000; k++ {
				if err := e.WriteToken(jsontext.BeginArray); err != nil {
					panic(err)
				}
			}
			sink++
		})
	case "xmldeep":
		name := strings.Repeat("e", 4000)
		return letGoLoop(kind, n, func() {
			e := xml.NewEncoder(io.Discard)
			for k := 0; k < 1000; k++ {
				e.EncodeToken(xml.StartElement{Name: xml.Name{Local: name}})
				e.Flush()
			}
			sink++
		})
	case "xmlattrs":
		attrs := make([]xml.Attr, 10000)
		for k := range attrs {
			attrs[k] = xml.Attr{Name: xml.Name{Local: "attribute_" + strconv.Itoa(k)}, Value: "v"}
		}
		return letGoLoop(kind, n, func() {
			e := xml.NewEncoder(io.Discard)
			e.EncodeToken(xml.StartElement{Name: xml.Name{Local: "e"}, Attr: attrs})
			e.Flush()
			sink++
		})
	}
	fmt.Fprintln(os.Stderr, "json: no letgo case called", kind)
	return 2
}
