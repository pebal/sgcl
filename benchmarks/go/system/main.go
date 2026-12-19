// The io module's system counterparts in Go: os/user, an atomic write
// written out (os.CreateTemp, Write, Sync, Rename, the directory's Sync),
// os.CopyFS, syscall.Statfs, os.UserConfigDir, runtime.NumCPU, io/fs over
// fstest.MapFS and os.DirFS; one case per
// run (benchmarks/io/io.cpp has the SGCL side, the same files). Prints one
// line, ns per operation.
package main

import (
	"fmt"
	"io/fs"
	"os"
	"os/user"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"syscall"
	"testing/fstest"
	"time"
	"unicode/utf8"
)

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

func report(what string, wall float64, ops int64) {
	fmt.Printf("io %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall*1e9/float64(ops), float64(ops)/wall, wall, cpuSeconds())
}

func scratch(name string) string {
	dir := os.Getenv("TMPDIR")
	if dir == "" {
		dir = "/tmp"
	}
	root := filepath.Join(dir, fmt.Sprintf("sgcl_bench_io_%s_go_%d", name, os.Getpid()))
	os.RemoveAll(root)
	os.MkdirAll(root, 0o777)
	return root
}

// The tree copydir copies: 10 directories of 20 files of 4 KB (os.CopyFS takes no links)
func tree(root string) {
	data := make([]byte, 4096)
	for i := range data {
		data[i] = byte(i)
	}
	for d := 0; d < 10; d++ {
		dir := filepath.Join(root, fmt.Sprintf("d%02d", d))
		os.MkdirAll(dir, 0o755)
		for f := 0; f < 20; f++ {
			os.WriteFile(filepath.Join(dir, fmt.Sprintf("f%02d.bin", f)), data, 0o644)
		}
	}
}

// renameio's way: a temporary in the directory, synced, renamed, the directory synced
func atomicWrite(path string, data []byte) error {
	dir := filepath.Dir(path)
	f, err := os.CreateTemp(dir, "."+filepath.Base(path)+".tmp-*")
	if err != nil {
		return err
	}
	if _, err := f.Write(data); err != nil {
		f.Close()
		os.Remove(f.Name())
		return err
	}
	if err := f.Sync(); err != nil {
		f.Close()
		os.Remove(f.Name())
		return err
	}
	if err := f.Close(); err != nil {
		os.Remove(f.Name())
		return err
	}
	if err := os.Rename(f.Name(), path); err != nil {
		os.Remove(f.Name())
		return err
	}
	d, err := os.Open(dir)
	if err != nil {
		return err
	}
	defer d.Close()
	return d.Sync()
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: system <lookupuid|lookupname|groupids|atomicwrite|plainwrite|copydir|diskusage|datadir|cores|fsmemread|fsdirread|pathext|pathextkept|pathextlong|exists|existskept|existslong> [n]")
		os.Exit(2)
	}
	what := os.Args[1]
	var n int64
	if len(os.Args) > 2 {
		n, _ = strconv.ParseInt(os.Args[2], 10, 64)
	}
	ok := int64(0)
	uid := strconv.Itoa(os.Getuid())
	switch what {
	case "lookupuid":
		if n == 0 {
			n = 100000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if u, err := user.LookupId(uid); err == nil && u.Uid == uid {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "lookupname":
		if n == 0 {
			n = 100000
		}
		me, _ := user.LookupId(uid)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if u, err := user.Lookup(me.Username); err == nil && u.Uid == uid {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "groupids":
		if n == 0 {
			n = 20000
		}
		me, _ := user.LookupId(uid)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if g, err := me.GroupIds(); err == nil && len(g) > 0 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "atomicwrite", "plainwrite":
		if n == 0 {
			n = 200
		}
		root := scratch(what)
		data := make([]byte, 4096)
		path := filepath.Join(root, "state.json")
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			var err error
			if what == "atomicwrite" {
				err = atomicWrite(path, data)
			} else {
				err = os.WriteFile(path, data, 0o666)
			}
			if err == nil {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "tempfile":
		if n == 0 {
			n = 2000
		}
		root := scratch(what)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if f, err := os.CreateTemp(root, "t-*.tmp"); err == nil {
				if f.Close() == nil && os.Remove(f.Name()) == nil {
					ok++
				}
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "copydir":
		if n == 0 {
			n = 20
		}
		root := scratch(what)
		src := filepath.Join(root, "src")
		tree(src)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			dst := filepath.Join(root, fmt.Sprintf("dst%d", i))
			if err := os.CopyFS(dst, os.DirFS(src)); err == nil {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "removeall":
		// copydir's tree removed n times, its making not timed (SGCL: io removeall)
		if n == 0 {
			n = 200
		}
		root := scratch(what)
		total := 0.0
		for i := int64(0); i < n; i++ {
			t := filepath.Join(root, fmt.Sprintf("t%d", i))
			tree(t)
			t0 := time.Now()
			if err := os.RemoveAll(t); err == nil {
				ok++
			}
			total += time.Since(t0).Seconds()
		}
		report(what, total, n)
		os.RemoveAll(root)
	case "diskusage":
		if n == 0 {
			n = 200000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			var s syscall.Statfs_t
			if syscall.Statfs("/", &s) == nil && s.Blocks > 0 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "datadir":
		if n == 0 {
			n = 1000000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if d, err := os.UserConfigDir(); err == nil && d != "" {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "fsmemread", "fsdirread":
		if n == 0 {
			n = 200000
		}
		data := make([]byte, 4096)
		var files fs.FS = fstest.MapFS{"css/site.css": &fstest.MapFile{Data: data}}
		root := scratch(what)
		if what == "fsdirread" {
			os.MkdirAll(filepath.Join(root, "site", "css"), 0o755)
			os.WriteFile(filepath.Join(root, "site", "css", "site.css"), data, 0o644)
			files = os.DirFS(filepath.Join(root, "site"))
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if b, err := fs.ReadFile(files, "css/site.css"); err == nil && len(b) == 4096 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "fsmemstat", "fsmemstatkept", "fsdirstat", "fsdirstatkept", "fsmemreadkept", "fsdirreadkept", "fsdiropenkept":
		// Go's names are strings either way: the literal and the kept
		// cases are one work, as the sgcl cases' output lines are
		stat := strings.Contains(what, "stat")
		if n == 0 {
			if stat {
				n = 1000000
			} else {
				n = 200000
			}
		}
		data := make([]byte, 4096)
		var files fs.FS = fstest.MapFS{"css/site.css": &fstest.MapFile{Data: data}}
		root := scratch(what)
		if strings.HasPrefix(what, "fsdir") {
			os.MkdirAll(filepath.Join(root, "site", "css"), 0o755)
			os.WriteFile(filepath.Join(root, "site", "css", "site.css"), data, 0o644)
			files = os.DirFS(filepath.Join(root, "site"))
		}
		name := "css/site.css"
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			switch {
			case what == "fsdiropenkept":
				if f, err := files.Open(name); err == nil && f.Close() == nil {
					ok++
				}
			case stat:
				if fi, err := fs.Stat(files, name); err == nil && fi.Size() == 4096 {
					ok++
				}
			default:
				if b, err := fs.ReadFile(files, name); err == nil && len(b) == 4096 {
					ok++
				}
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "parsefloat":
		// bench_io's sixteen texts in turn through strconv.ParseFloat(s, 64)
		if n == 0 {
			n = 10000000
		}
		texts := [16]string{"0.5", "123456", "3.141592653589793", "-2.5e-3", "1_000.25", "6.02214076e23", "0x1.8p1",
			"-0x1p-2", "Inf", "-infinity", "NaN", "0.0001", "42", "1.7976931348623157e308",
			"2.5e-300", "0x_1F.8p-4"}
		sum := 0.0
		for i := int64(0); i < n/16; i++ {
			strconv.ParseFloat(texts[i&15], 64)
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			v, err := strconv.ParseFloat(texts[i&15], 64)
			if err == nil {
				ok++
			}
			if v == v {
				sum += v
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		if sum == 1 {
			fmt.Println(sum)
		}
	case "cores":
		if n == 0 {
			n = 1000000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if runtime.NumCPU() > 0 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "pathext", "pathextkept", "pathextlong", "pathextslice":
		// a Go string is a view: the four are one call of filepath.Ext
		if n == 0 {
			n = 20000000
		}
		kept := "logs/2026/app.tar.gz"
		long := strings.Repeat("dir/", 74) + "f.gz"
		path := kept
		if what == "pathextlong" {
			path = long
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if len(filepath.Ext(path)) == 3 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "join2", "join5":
		if n == 0 {
			n = 5000000
		}
		a, b, c, d, e := "usr", "local", "lib", "sgcl", "libsgcl.a"
		t0 := time.Now()
		if what == "join2" {
			for i := int64(0); i < n; i++ {
				if len(filepath.Join(a, b)) == 9 {
					ok++
				}
			}
		} else {
			for i := int64(0); i < n; i++ {
				if len(filepath.Join(a, b, c, d, e)) == 28 {
					ok++
				}
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "readdir":
		if n == 0 {
			n = 20000
		}
		root := scratch(what)
		for i := 0; i < 20; i++ {
			os.WriteFile(filepath.Join(root, "f"+strconv.Itoa(i)), make([]byte, 16), 0o666)
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if es, err := os.ReadDir(root); err == nil && len(es) == 20 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "readfile":
		if n == 0 {
			n = 100000
		}
		root := scratch(what)
		path := filepath.Join(root, "readfile")
		os.WriteFile(path, make([]byte, 4096), 0o666)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if b, err := os.ReadFile(path); err == nil && len(b) == 4096 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "openkept":
		if n == 0 {
			n = 300000
		}
		root := scratch(what)
		path := filepath.Join(root, "f")
		os.WriteFile(path, []byte("x"), 0o644)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if f, err := os.Open(path); err == nil && f.Close() == nil {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "readtextfiles":
		// fs.WalkDir over os.DirFS, each name matched (path.Match), stat,
		// read and checked as UTF-8, kept in a map: read_text_files' work
		if n == 0 {
			n = 200
		}
		root := scratch(what)
		text := []byte(strings.Repeat("x", 64))
		for i := 0; i < 1000; i++ {
			os.WriteFile(filepath.Join(root, "f"+strconv.Itoa(i)+".txt"), text, 0o644)
		}
		tree := os.DirFS(root)
		read := func() int {
			out := map[string]string{}
			err := fs.WalkDir(tree, ".", func(p string, d fs.DirEntry, err error) error {
				if err != nil || d.IsDir() {
					return err
				}
				if m, _ := filepath.Match("*.txt", p); !m {
					return nil
				}
				if fi, err := fs.Stat(tree, p); err != nil || !fi.Mode().IsRegular() {
					return fs.ErrInvalid
				}
				b, err := fs.ReadFile(tree, p)
				if err != nil || !utf8.Valid(b) {
					return fs.ErrInvalid
				}
				out[p] = string(b)
				return nil
			})
			if err != nil {
				return -1
			}
			return len(out)
		}
		read()
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if read() == 1000 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		os.RemoveAll(root)
	case "fsfilereadat":
		if n == 0 {
			n = 1000000
		}
		root := scratch(what)
		os.WriteFile(filepath.Join(root, "f"), make([]byte, 4096), 0o644)
		r, err := os.OpenRoot(root)
		if err != nil {
			os.Exit(1)
		}
		f, err := r.Open("f")
		if err != nil {
			os.Exit(1)
		}
		buffer := make([]byte, 4096)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if m, err := f.ReadAt(buffer, 0); err == nil && m == 4096 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
		f.Close()
		r.Close()
		os.RemoveAll(root)
	case "statkept":
		if n == 0 {
			n = 300000
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if fi, err := os.Stat("/usr/bin"); err == nil && len(fi.Name()) == 3 {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	case "exists", "existskept", "existslong":
		if n == 0 {
			n = 300000
		}
		path := "/usr"
		if what == "existslong" {
			path = strings.Repeat("/.", 149) + "/usr"
		}
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if _, err := os.Stat(path); err == nil {
				ok++
			}
		}
		report(what, time.Since(t0).Seconds(), n)
	default:
		fmt.Fprintln(os.Stderr, "unknown case", what)
		os.Exit(2)
	}
	if ok != n {
		os.Exit(1)
	}
}
