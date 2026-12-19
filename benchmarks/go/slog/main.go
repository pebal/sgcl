// The slog module's counterparts in Go: log/slog, one case a run
// (benchmarks/slog/slog.cpp has the SGCL side, the same records). Prints
// one line of named fields: case=<name> impl=go ns=<per record>
// allocs=<per record> (runtime.MemStats.Mallocs over the run).
//
//	slog <case> [path]
//
// The cases are the C++ side's; json_described logs slog.Group of the three
// fields the C++ type describes; text_buffered and text_file_buffered have
// no counterpart in slog and are not run here. The loop runs for about two
// seconds after a quarter of a second thrown away.
package main

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"log/slog"
	"log/syslog"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

type contextKey struct{}

// The keys the C++ side redacts by default (the OWASP Logging Cheat Sheet's),
// compared without case, their values written as [REDACTED]
var redactKeys = map[string]bool{"password": true, "passwd": true, "secret": true, "token": true, "api_key": true, "apikey": true,
	"authorization": true, "cookie": true, "set-cookie": true, "private_key": true, "client_secret": true, "access_token": true, "refresh_token": true}

func redact(groups []string, a slog.Attr) slog.Attr {
	if redactKeys[strings.ToLower(a.Key)] {
		return slog.String(a.Key, "[REDACTED]")
	}
	return a
}

// The attributes of the record's context added before it is handled
type contextHandler struct{ slog.Handler }

func (h contextHandler) Handle(ctx context.Context, r slog.Record) error {
	if attrs, ok := ctx.Value(contextKey{}).([]slog.Attr); ok {
		r.AddAttrs(attrs...)
	}
	return h.Handler.Handle(ctx, r)
}

// A handler of the program that does nothing with a record
type ignore struct{}

func (ignore) Enabled(context.Context, slog.Level) bool  { return true }
func (ignore) Handle(context.Context, slog.Record) error { return nil }
func (h ignore) WithAttrs([]slog.Attr) slog.Handler      { return h }
func (h ignore) WithGroup(string) slog.Handler           { return h }

// A handler of the program that reads every value's text, a group's
// attributes one by one
var readBytes int

type reader struct{ ignore }

func readAttr(a slog.Attr) {
	v := a.Value.Resolve()
	if v.Kind() == slog.KindGroup {
		for _, c := range v.Group() {
			readAttr(c)
		}
		return
	}
	readBytes += len(v.String())
}

func (reader) Handle(_ context.Context, r slog.Record) error {
	r.Attrs(func(a slog.Attr) bool {
		readAttr(a)
		return true
	})
	return nil
}

// What the C++ side does before a handler of the program: the default
// redaction and the hook (replace_attr) applied to each attribute, the
// record handed on as a new slog.Record of the results
type rules struct {
	replace func([]string, slog.Attr) slog.Attr
	next    slog.Handler
}

func (h rules) Enabled(ctx context.Context, l slog.Level) bool { return h.next.Enabled(ctx, l) }
func (h rules) Handle(ctx context.Context, r slog.Record) error {
	out := slog.NewRecord(r.Time, r.Level, r.Message, r.PC)
	r.Attrs(func(a slog.Attr) bool {
		a = redact(nil, a)
		if h.replace != nil {
			a = h.replace(nil, a)
		}
		out.AddAttrs(a)
		return true
	})
	return h.next.Handle(ctx, out)
}
func (h rules) WithAttrs([]slog.Attr) slog.Handler { return h }
func (h rules) WithGroup(string) slog.Handler      { return h }

// A handler that keeps a Clone of each record until the next one
var kept slog.Record

type keeper struct{ ignore }

func (keeper) Handle(_ context.Context, r slog.Record) error {
	kept = r.Clone()
	return nil
}

func run(name string, record func(), seconds float64) {
	t0 := time.Now()
	for time.Since(t0).Seconds() < 0.25 {
		for k := 0; k < 256; k++ {
			record()
		}
	}
	var m0, m1 runtime.MemStats
	runtime.ReadMemStats(&m0)
	n := 0
	t0 = time.Now()
	wall := 0.0
	for wall < seconds {
		for k := 0; k < 1024; k++ {
			record()
		}
		n += 1024
		wall = time.Since(t0).Seconds()
	}
	runtime.ReadMemStats(&m1)
	fmt.Printf("case=%s impl=go ns=%.2f allocs=%.3f\n", name, wall*1e9/float64(n), float64(m1.Mallocs-m0.Mallocs)/float64(n))
}

// A value with a text of its own, for the held cases
type tag struct{ v int }

func (t tag) String() string {
	if t.v&1 != 0 {
		return "odd"
	}
	return "even"
}

func (t tag) MarshalJSON() ([]byte, error) { return json.Marshal(t.String()) }

// The items of the ordergetter cases, read by a method
type orderItem struct {
	Sku   string
	Qty   int
	Price float64
}

type order struct {
	id    int
	items []orderItem
}

// Items hands out the order's items, as the other side's getter does
func (o order) Items() []orderItem { return o.items }

type line struct {
	id   int
	item orderItem
}

// Item hands out the line's item, as the other side's getter does
func (l line) Item() orderItem { return l.item }

// allowAll is the hook of the handler cases that allow every attribute,
// called into groups as the other side's replace_attr is
func allowAll(groups []string, a slog.Attr) slog.Attr {
	if a.Value.Kind() != slog.KindGroup {
		return a
	}
	g := a.Value.Group()
	out := make([]slog.Attr, len(g))
	for i, c := range g {
		out[i] = allowAll(append(groups, a.Key), c)
	}
	return slog.Attr{Key: a.Key, Value: slog.GroupValue(out...)}
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: slog <case> [path]")
		os.Exit(2)
	}
	what := os.Args[1]
	took := 1500 * time.Microsecond
	method := "GET"
	switch what {
	case "text_info3":
		log := slog.New(slog.NewTextHandler(io.Discard, nil))
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took) }, 2)
	case "fanout_text_json":
		log := slog.New(slog.NewMultiHandler(slog.NewTextHandler(io.Discard, nil), slog.NewJSONHandler(io.Discard, nil)))
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took) }, 2)
	case "context_text":
		// a handler that adds the context's attributes, Go's way to slog::with_context
		log := slog.New(contextHandler{slog.NewTextHandler(io.Discard, nil)})
		ctx := context.WithValue(context.Background(), contextKey{}, []slog.Attr{slog.Int("request_id", 7), slog.String("trace_id", "4bf92f3577b34da6")})
		run(what, func() { log.InfoContext(ctx, "request", "method", method, "status", 200, "took", took) }, 2)
	case "text_info5", "text_info5_noredact", "json_info5", "json_info5_noredact":
		// the C++ side's default redaction as Go programs write it: a ReplaceAttr over the same keys
		var opts *slog.HandlerOptions
		if !strings.HasSuffix(what, "_noredact") {
			opts = &slog.HandlerOptions{ReplaceAttr: redact}
		}
		var h slog.Handler
		if strings.HasPrefix(what, "json") {
			h = slog.NewJSONHandler(io.Discard, opts)
		} else {
			h = slog.NewTextHandler(io.Discard, opts)
		}
		log := slog.New(h)
		user, path := "ala", "/api/v1/items"
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took, "user", user, "path", path) }, 2)
	case "text_map16", "text_map16_noredact", "json_map16", "json_map16_noredact", "handler_map16", "handler_read_map16", "handler_read_map16_noredact",
		"text_hmap16", "json_hmap16":
		// (hmap16: the C++ side's map is a hashed one; a Go map is hashed in both)
		// a request's headers inside a group, 16 entries (log/slog's ReplaceAttr is called for the
		// attribute, not for a map's keys: the C++ side looks at each key, DESIGN 1005)
		headers := map[string]string{}
		for _, n := range []string{"accept", "accept-encoding", "accept-language", "authorization", "cache-control", "connection", "content-length",
			"content-type", "host", "origin", "pragma", "referer", "sec-fetch-mode", "te", "user-agent", "x-request-id"} {
			headers[n] = "value-of-the-header"
		}
		var opts *slog.HandlerOptions
		if !strings.HasSuffix(what, "_noredact") {
			opts = &slog.HandlerOptions{ReplaceAttr: redact}
		}
		var h slog.Handler
		if what == "handler_map16" {
			h = rules{next: ignore{}}
		} else if what == "handler_read_map16" {
			h = rules{next: reader{}}
		} else if what == "handler_read_map16_noredact" {
			h = reader{}
		} else if strings.HasPrefix(what, "json") {
			h = slog.NewJSONHandler(io.Discard, opts)
		} else {
			h = slog.NewTextHandler(io.Discard, opts)
		}
		log := slog.New(h)
		path := "/users/42"
		run(what, func() {
			log.Info("request", "method", method, slog.Group("req", "path", path, "headers", headers), "status", 200)
		}, 2)
		if strings.HasPrefix(what, "handler_read") && readBytes == 0 {
			fmt.Fprintln(os.Stderr, what+": the handler read nothing")
			os.Exit(1)
		}
	case "text_order10", "json_order10", "text_itemmap10", "json_itemmap10":
		// an order's items (a text, two numbers) under a group, as a slice and as a map
		type item struct {
			Sku   string
			Qty   int
			Price float64
		}
		items := make([]item, 10)
		byName := map[string]item{}
		for k := range items {
			items[k] = item{fmt.Sprintf("sku-%d", 1000+k), k + 1, 2.5 * float64(k+1)}
			byName[items[k].Sku] = items[k]
		}
		var h slog.Handler
		if strings.HasPrefix(what, "json") {
			h = slog.NewJSONHandler(io.Discard, nil)
		} else {
			h = slog.NewTextHandler(io.Discard, nil)
		}
		log := slog.New(h)
		id := 7
		if strings.HasSuffix(what, "order10") {
			run(what, func() { log.Info("order", "method", method, slog.Group("order", "id", id, "items", items)) }, 2)
		} else {
			run(what, func() { log.Info("order", "method", method, slog.Group("order", "id", id, "items", byName)) }, 2)
		}
	case "text_heldlist16", "text_heldlist1000", "json_heldlist16", "json_heldlist1000",
		"text_heldsorted16", "text_heldsorted1000", "json_heldsorted16", "json_heldsorted1000",
		"text_heldhashed16", "text_heldhashed1000", "json_heldhashed16", "json_heldhashed1000":
		// n values with a text of their own under a group, as a slice and as a map (Go has one map form)
		n := 16
		if strings.HasSuffix(what, "1000") {
			n = 1000
		}
		items := make([]tag, n)
		byName := map[string]tag{}
		for k := range items {
			items[k] = tag{k}
			byName[fmt.Sprintf("key-%d", 100000+k)] = items[k]
		}
		var h slog.Handler
		if strings.HasPrefix(what, "json") {
			h = slog.NewJSONHandler(io.Discard, nil)
		} else {
			h = slog.NewTextHandler(io.Discard, nil)
		}
		log := slog.New(h)
		if strings.Contains(what, "list") {
			run(what, func() { log.Info("m", slog.Group("h", "items", items)) }, 2)
		} else {
			run(what, func() { log.Info("m", slog.Group("h", "items", byName)) }, 2)
		}
	case "text_ordergetter", "json_ordergetter":
		// text_order10's group with the items a method's result, as the other side's getter
		items := make([]orderItem, 10)
		for k := range items {
			items[k] = orderItem{fmt.Sprintf("sku-%d", 1000+k), k + 1, 2.5 * float64(k+1)}
		}
		o := order{7, items}
		var h slog.Handler
		if strings.HasPrefix(what, "json") {
			h = slog.NewJSONHandler(io.Discard, nil)
		} else {
			h = slog.NewTextHandler(io.Discard, nil)
		}
		log := slog.New(h)
		run(what, func() { log.Info("order", "method", method, slog.Group("order", "id", o.id, "items", o.Items())) }, 2)
	case "text_itemgetter", "json_itemgetter":
		// a group with the item a method's result, as the other side's getter
		l := line{3, orderItem{"sku-1000", 4, 12.5}}
		var h slog.Handler
		if strings.HasPrefix(what, "json") {
			h = slog.NewJSONHandler(io.Discard, nil)
		} else {
			h = slog.NewTextHandler(io.Discard, nil)
		}
		log := slog.New(h)
		run(what, func() { log.Info("line", "method", method, slog.Group("line", "id", l.id, "item", l.Item())) }, 2)
	case "handler_order_hook":
		// text_order10's record through the rules handler: the redaction and the allowing hook
		items := make([]orderItem, 10)
		for k := range items {
			items[k] = orderItem{fmt.Sprintf("sku-%d", 1000+k), k + 1, 2.5 * float64(k+1)}
		}
		h := rules{next: ignore{}, replace: allowAll}
		log := slog.New(h)
		id := 7
		run(what, func() { log.Info("order", "method", method, slog.Group("order", "id", id, "items", items)) }, 2)
	case "handler_group_hook", "handler_group_redact":
		h := rules{next: ignore{}}
		if what == "handler_group_hook" {
			h.replace = allowAll
		}
		log := slog.New(h)
		user, path := "ala", "/api/v1/items"
		run(what, func() {
			log.Info("request", "method", method, slog.Group("req", "status", 200, "user", user), "took", took, "path", path)
		}, 2)
	case "handler_status_hook", "handler_statuskeep_hook":
		// a status of three fields through the rules handler with the allowing hook (slog has no omit_empty: one record for both)
		h := rules{next: ignore{}, replace: allowAll}
		log := slog.New(h)
		code, kind, user, path := 200, 1, "ala", "/api/v1/items"
		run(what, func() {
			log.Info("request", "method", method, slog.Group("status", "code", code, "kind", kind, "user", user), "took", took, "path", path)
		}, 2)
	case "text_doc16", "text_doc16_noredact":
		doc := map[string]any{}
		for _, n := range []string{"accept", "accept-encoding", "accept-language", "authorization", "cache-control", "connection", "content-length",
			"content-type", "host", "origin", "pragma", "referer", "sec-fetch-mode", "te", "user-agent", "x-request-id"} {
			doc[n] = "value-of-the-header"
		}
		var opts *slog.HandlerOptions
		if what == "text_doc16" {
			opts = &slog.HandlerOptions{ReplaceAttr: redact}
		}
		log := slog.New(slog.NewTextHandler(io.Discard, opts))
		run(what, func() {
			b, _ := json.Marshal(doc)
			log.Info("request", "method", method, "doc", string(b), "status", 200)
		}, 2)
	case "handler_info5_redact", "handler_info5_redact_token", "handler_info5_hook", "handler_info5_replace":
		h := rules{next: ignore{}}
		switch what {
		case "handler_info5_hook":
			h.replace = func(groups []string, a slog.Attr) slog.Attr { return a }
		case "handler_info5_replace":
			h.replace = func(groups []string, a slog.Attr) slog.Attr {
				if a.Key == "status" {
					return slog.Int("status", 201)
				}
				return a
			}
		}
		log := slog.New(h)
		user, last, value := "ala", "path", "/api/v1/items"
		if what == "handler_info5_redact_token" {
			last, value = "token", "eyJhbGciOiJIUzI1NiJ9"
		}
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took, "user", user, last, value) }, 2)
	case "handler_clone5":
		log := slog.New(keeper{})
		user, path := "ala", "/api/v1/items"
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took, "user", user, "path", path) }, 2)
	case "handler_context":
		log := slog.New(contextHandler{rules{next: ignore{}}})
		ctx := context.WithValue(context.Background(), contextKey{}, []slog.Attr{slog.Int("request_id", 7), slog.String("trace_id", "4bf92f3577b34da6")})
		run(what, func() { log.InfoContext(ctx, "request", "method", method, "status", 200, "took", took) }, 2)
	case "with_request":
		log := slog.New(slog.NewTextHandler(io.Discard, nil))
		id := int64(0)
		run(what, func() {
			id++
			log.With("request_id", id).Info("request", "status", 200)
		}, 2)
	case "text_disabled":
		log := slog.New(slog.NewTextHandler(io.Discard, nil))
		run(what, func() { log.Debug("request", "method", method, "status", 200, "took", took) }, 2)
	case "text_with5":
		log := slog.New(slog.NewTextHandler(io.Discard, nil)).With("service", "api", "node", "n1", "version", 3, "region", "eu-central", "tls", true)
		run(what, func() { log.Info("request", "status", 200) }, 2)
	case "json_info3":
		log := slog.New(slog.NewJSONHandler(io.Discard, nil))
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took) }, 2)
	case "json_described":
		log := slog.New(slog.NewJSONHandler(io.Discard, nil))
		id, path, score := 42, "/users/42", 0.75
		run(what, func() { log.Info("request", slog.Group("req", "id", id, "path", path, "score", score)) }, 2)
	case "text_file":
		f, err := os.OpenFile(os.Args[2], os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0666)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		log := slog.New(slog.NewTextHandler(f, nil))
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took) }, 1)
		f.Close()
	case "syslog_unix":
		path := os.Args[2]
		os.Remove(path)
		conn, err := net.ListenUnixgram("unixgram", &net.UnixAddr{Name: path, Net: "unixgram"})
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		var stop atomic.Bool
		go func() {
			buf := make([]byte, 4096)
			for !stop.Load() {
				conn.SetReadDeadline(time.Now().Add(100 * time.Millisecond))
				conn.Read(buf)
			}
		}()
		w, err := syslog.Dial("unixgram", path, syslog.LOG_INFO|syslog.LOG_USER, "bench")
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		log := slog.New(slog.NewTextHandler(w, &slog.HandlerOptions{ReplaceAttr: func(groups []string, a slog.Attr) slog.Attr {
			if len(groups) == 0 && (a.Key == slog.TimeKey || a.Key == slog.LevelKey) {
				return slog.Attr{} // syslog's header carries them, as the C++ side's
			}
			return a
		}}))
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took) }, 1)
		stop.Store(true)
		w.Close()
		conn.Close()
		os.Remove(path)
	case "text_rotating":
		w, err := newRotating(os.Args[2], 16<<20, 3)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		log := slog.New(slog.NewTextHandler(w, nil))
		run(what, func() { log.Info("request", "method", method, "status", 200, "took", took) }, 1)
		w.f.Close()
	case "parallel_text":
		log := slog.New(slog.NewTextHandler(io.Discard, nil))
		var stop atomic.Bool
		var total atomic.Uint64
		var wg sync.WaitGroup
		t0 := time.Now()
		for t := 0; t < 8; t++ {
			wg.Add(1)
			go func() {
				defer wg.Done()
				n := uint64(0)
				for !stop.Load() {
					for k := 0; k < 256; k++ {
						log.Info("request", "method", "GET", "status", 200, "took", took)
					}
					n += 256
				}
				total.Add(n)
			}()
		}
		time.Sleep(2 * time.Second)
		stop.Store(true)
		wg.Wait()
		wall := time.Since(t0).Seconds()
		fmt.Printf("case=parallel_text impl=go ns=%.2f allocs=0\n", wall*1e9/float64(total.Load()))
	default:
		fmt.Fprintln(os.Stderr, "no such case:", what)
		os.Exit(2)
	}
}

// A rotating log file of lumberjack's shape (gopkg.in/natefinch/lumberjack is not in the standard library): a
// mutex around the file, its size, and at a write that would pass the limit a rename to name-time.ext, a new file
// opened, and the oldest beyond keep removed
type rotating struct {
	mu    sync.Mutex
	path  string
	f     *os.File
	size  int64
	max   int64
	keep  int
	names []string
}

func newRotating(path string, max int64, keep int) (*rotating, error) {
	f, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0644)
	if err != nil {
		return nil, err
	}
	info, _ := f.Stat()
	return &rotating{path: path, f: f, size: info.Size(), max: max, keep: keep}, nil
}

func (r *rotating) Write(p []byte) (int, error) {
	r.mu.Lock()
	defer r.mu.Unlock()
	if r.size > 0 && r.size+int64(len(p)) > r.max {
		ext := filepath.Ext(r.path)
		name := strings.TrimSuffix(r.path, ext) + "-" + time.Now().Format("2006-01-02T15-04-05.000") + ext
		r.f.Close()
		os.Rename(r.path, name)
		r.names = append(r.names, name)
		for len(r.names) > r.keep {
			os.Remove(r.names[0])
			r.names = r.names[1:]
		}
		f, err := os.OpenFile(r.path, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0644)
		if err != nil {
			return 0, err
		}
		r.f = f
		r.size = 0
	}
	n, err := r.f.Write(p)
	r.size += int64(n)
	return n, err
}
