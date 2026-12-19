// Same shape as benchmarks/txt/stencil.cpp: a template read once and
// written many times, over a stream of a thousand different values.
//   stencil [op=simple] [count]
// ops: empty simple five spec branch pipe deep miss rows rows100 to tree calls
// typed typed_ints typed_rows typed_map typed_map_nested typed_map_nested1k
// typed_getter typed_recgetter (the data
// Go structs, as the other side's are described types of the program's;
// typed_getter's rows and typed_recgetter's record a method's result)
// (tree: a template calling itself over a binary tree of seven levels, 127
// calls a page; calls: a define called once a row over 200 rows)
// `to` writes into a buffer the caller keeps (bytes.Buffer, Reset each
// turn); every other op builds a fresh string, which is what render()
// does on the other side.
// Prints nanoseconds per operation.
package main

import (
	"fmt"
	"math/rand"
	"os"
	"strconv"
	"strings"
	"text/template"
	"time"
)

const values = 1024

func sourceFor(op string) string {
	switch op {
	case "empty":
		return "nothing happens here and it takes forty-five ch"
	case "simple":
		return "{{ .n }} left"
	case "five":
		return "{{ .a }} {{ .b }} {{ .c }} {{ .d }} {{ .e }}"
	case "spec":
		return `{{ printf "%8.2f" .d }}`
	case "branch":
		return "{{ if .on }}yes{{ else }}no{{ end }}"
	case "pipe":
		return "{{ .name | upper | trim }}"
	case "deep":
		return "{{ .a.b.c.d }}"
	case "miss":
		return "{{ .nosuchname }}"
	case "tree":
		return `{{ define "node" }}<li>{{ .n }}{{ range .kids }}{{ template "node" . }}` +
			`{{ end }}</li>{{ end }}<ul>{{ template "node" . }}</ul>`
	case "calls":
		return `{{ define "item" }}<li>{{ .who }}: {{ if .on }}on{{ else }}off{{ end }}</li>{{ end }}` +
			`<ul>{{ range .rows }}{{ template "item" . }}{{ end }}</ul>`
	case "rows", "rows100", "to":
		return "<ul>{{ range .rows }}<li>{{ .who }}: " +
			"{{ if .on }}on{{ else }}off{{ end }}</li>{{ end }}</ul>"
	case "typed":
		return "{{ .Id }} {{ .Name }} {{ .Score }} {{ .On }}"
	case "typed_ints":
		return "{{ range .Nums }}{{ . }},{{ end }}"
	case "typed_rows":
		return "<ul>{{ range .Rows }}<li>{{ .Who }}: " +
			"{{ if .On }}on{{ else }}off{{ end }}</li>{{ end }}</ul>"
	case "typed_map":
		return "<ul>{{ range $k, $v := .Rows }}<li>{{ $k }}</li>{{ end }}</ul>"
	case "typed_map_nested", "typed_map_nested1k":
		return "<ul>{{ range $k, $v := .Rows }}<li>{{ $k }}:{{ range $v.Nums }} {{ . }}{{ end }}</li>{{ end }}</ul>"
	case "typed_getter":
		return "<ul>{{ range .Items }}<li>{{ .Who }}: " +
			"{{ if .On }}on{{ else }}off{{ end }}</li>{{ end }}</ul>"
	case "typed_recgetter":
		return "{{ .F.Id }} {{ .F.Name }} {{ .F.Score }} {{ .F.On }}"
	}
	// an op this side does not know is refused, never run as another
	fmt.Fprintln(os.Stderr, "usage: stencil [parse] <empty|simple|five|spec|branch|rows|rows100|pipe|deep|miss|to|tree|calls|typed|typed_ints|typed_rows|typed_map|typed_map_nested|typed_map_nested1k|typed_getter|typed_recgetter> [count]")
	os.Exit(2)
	return ""
}

func countFor(op string, given int) int {
	if given != 0 {
		return given
	}
	switch op {
	case "rows100":
		return 20000
	case "rows", "to":
		return 200000
	case "pipe":
		return 500000
	case "tree", "calls":
		return 30000
	case "typed_rows", "typed_map", "typed_getter":
		return 200000
	case "typed_map_nested":
		return 100000
	case "typed_map_nested1k":
		return 1000
	case "typed", "typed_ints", "typed_recgetter":
		return 500000
	}
	return 1000000
}

// A node of the tree op: its number and two children, seven levels
func treeNode(n, level int) any {
	kids := []any{}
	if level < 6 {
		kids = []any{treeNode(2*n+1, level+1), treeNode(2*n+2, level+1)}
	}
	return map[string]any{"n": n, "kids": kids}
}

// how many pages of data an op cycles through (a power of two)
func valuesFor(op string) int {
	if op == "tree" {
		return 64
	}
	return values
}

func stream(op string, rows int) []any {
	rng := rand.New(rand.NewSource(1))
	out := make([]any, valuesFor(op))
	for i := range out {
		n := rng.Intn(1000000)
		d := float64(rng.Intn(100000)) + 0.5
		switch op {
		case "tree":
			out[i] = treeNode(n, 0)
		case "rows", "rows100", "to", "calls":
			made := make([]any, rows)
			for r := 0; r < rows; r++ {
				made[r] = map[string]any{
					"who": fmt.Sprintf("user%d", n+r),
					"on":  (n+r)&1 != 0,
				}
			}
			out[i] = map[string]any{"rows": made}
		case "deep":
			out[i] = map[string]any{"a": map[string]any{"b": map[string]any{
				"c": map[string]any{"d": n}}}}
		case "pipe":
			out[i] = map[string]any{"name": fmt.Sprintf("  user%d  ", n)}
		case "five":
			out[i] = map[string]any{"a": n, "b": n + 1, "c": n + 2, "d": n + 3, "e": n + 4}
		case "branch":
			out[i] = map[string]any{"on": n&1 != 0}
		default:
			out[i] = map[string]any{"n": n, "d": d, "on": n&1 != 0}
		}
	}
	return out
}

// The typed ops' values
type flat struct {
	Id    int64
	Name  string
	Score float64
	On    bool
}

type row struct {
	Who string
	On  bool
}

type ints struct{ Nums []int64 }

type rowList struct{ Rows []row }

type rowMap struct{ Rows map[string]row }

type nestedRow struct {
	Who  string
	Nums []int64
}

type nestedMap struct{ Rows map[string]nestedRow }

type rowGetter struct{ rows []row }

// Items hands out the rows, as typed_getter's getter does on the other side
func (x rowGetter) Items() []row { return x.rows }

type flatGetter struct{ f flat }

// F hands out the record, as typed_recgetter's getter does on the other side
func (x flatGetter) F() flat { return x.f }

func typedStream(op string) []any {
	rng := rand.New(rand.NewSource(1))
	out := make([]any, values)
	for i := range out {
		n := rng.Intn(1000000)
		switch op {
		case "typed":
			out[i] = flat{int64(n), fmt.Sprintf("user%d", n), float64(n%1000) + 0.5, n&1 != 0}
		case "typed_recgetter":
			out[i] = flatGetter{flat{int64(n), fmt.Sprintf("user%d", n), float64(n%1000) + 0.5, n&1 != 0}}
		case "typed_ints":
			x := ints{make([]int64, 10)}
			for r := range x.Nums {
				x.Nums[r] = int64(n)*7 + int64(r)
			}
			out[i] = x
		case "typed_rows":
			x := rowList{make([]row, 10)}
			for r := range x.Rows {
				x.Rows[r] = row{fmt.Sprintf("user%d", n+r), (n+r)&1 != 0}
			}
			out[i] = x
		case "typed_getter":
			x := rowGetter{make([]row, 10)}
			for r := range x.rows {
				x.rows[r] = row{fmt.Sprintf("user%d", n+r), (n+r)&1 != 0}
			}
			out[i] = x
		case "typed_map_nested", "typed_map_nested1k":
			entries := 10
			if op == "typed_map_nested1k" {
				entries = 1000
			}
			x := nestedMap{map[string]nestedRow{}}
			for r := 0; r < entries; r++ {
				nums := make([]int64, 4)
				for k := range nums {
					nums[k] = int64(n+r)*4 + int64(k)
				}
				x.Rows[fmt.Sprintf("user%d", n+r)] = nestedRow{fmt.Sprintf("user%d", n+r), nums}
			}
			out[i] = x
		default:
			x := rowMap{map[string]row{}}
			for r := 0; r < 10; r++ {
				x.Rows[fmt.Sprintf("user%d", n+r)] = row{fmt.Sprintf("user%d", n+r), (n+r)&1 != 0}
			}
			out[i] = x
		}
	}
	return out
}

var sink int

func main() {
	// `parse` reads the same source over and over and writes nothing:
	// what the compiled form saves every time a page is written
	args := os.Args[1:]
	parseOnly := len(args) > 0 && args[0] == "parse"
	if parseOnly {
		args = args[1:]
	}
	op := "simple"
	if len(args) > 0 {
		op = args[0]
	}
	given := 0
	if len(args) > 1 {
		given, _ = strconv.Atoi(args[1])
	}
	count := countFor(op, given)
	rows := 10
	if op == "rows100" {
		rows = 100
	}
	if op == "calls" {
		rows = 200
	}
	funcs := template.FuncMap{
		"upper": strings.ToUpper,
		"lower": strings.ToLower,
		"trim":  strings.TrimSpace,
	}
	t, err := template.New("b").Funcs(funcs).Parse(sourceFor(op))
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	data := stream(op, rows)
	if strings.HasPrefix(op, "typed") {
		data = typedStream(op)
	}
	mask := len(data) - 1

	// a warm-up pass, as the other side does
	for i := 0; i < 1000; i++ {
		var b strings.Builder
		t.Execute(&b, data[i&mask])
		sink += b.Len()
	}

	if parseOnly {
		source := sourceFor(op)
		start := time.Now()
		for i := 0; i < count; i++ {
			t, _ := template.New("b").Funcs(funcs).Parse(source)
			sink += len(t.Name())
		}
		fmt.Printf("go op=parse-%s count=%d ns/op=%.2f\n", op, count,
			float64(time.Since(start).Nanoseconds())/float64(count))
		return
	}

	start := time.Now()
	if op == "to" {
		var b strings.Builder
		for i := 0; i < count; i++ {
			b.Reset()
			t.Execute(&b, data[i&mask])
			sink += b.Len()
		}
	} else {
		for i := 0; i < count; i++ {
			var b strings.Builder
			t.Execute(&b, data[i&mask])
			sink += len(b.String())
		}
	}
	ns := float64(time.Since(start).Nanoseconds()) / float64(count)
	fmt.Printf("go op=%s count=%d ns/op=%.2f\n", op, count, ns)
}
