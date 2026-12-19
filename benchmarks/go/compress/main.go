// The Go side of benchmarks/compress/compress.cpp: the same text (words
// drawn by splitmix64), the same cases, one a run.
//
//	go run ./compress <deflate-0..9 [path]|deflate-text|deflate-short|inflate|inflate-stored|gunzip-stream|gunzip-stream-stored|zip-open>
//	go run ./compress stream-<encode|decode>-<flate|zlib|gzip|lzw>-<small|large>
//	                                            (a writer or a reader made per call over a
//	                                             bytes.Buffer, 256 B or 1 MB of the text; the
//	                                             stream cases of bench_compress, DESIGN 872)
//	go run ./compress tar-read <path.tar.bz2>   (the archive of bench_compress tar-make, bzip2'd:
//	                                             archive/tar over compress/bzip2, every entry read)
//	go run ./compress zip-read <path.zip>       (an archive of bench_compress zip-make, store, deflate or
//	                                             bzip2: archive/zip, compress/bzip2 registered for method 12)
//	go run ./compress zip-open-file <path.zip>  (zip-open's archive written to path, opened from the *os.File)
//	go run ./compress zip-read-file <path.zip>  (zip-read from the *os.File in place of memory)
//	go run ./compress archive-add-<small|large> <zip|tar>
//	                                            (1000 entries of 64 bytes of the text, or one of
//	                                             64 MiB, into an archive in a bytes.Buffer: zip
//	                                             stored by CreateHeader and Write, tar by
//	                                             WriteHeader and Write; ns per entry or MB/s,
//	                                             bench_compress's cases of DESIGN 1023)
//	go run ./compress zip-add-file <path>       (a file of 64 bytes of the text at path added to an
//	                                             archive in memory, stored, 1000 an archive: os.Open,
//	                                             Stat, FileInfoHeader, CreateHeader, io.Copy; ns per file)
package main

import (
	"archive/tar"
	"archive/zip"
	"bytes"
	"compress/bzip2"
	"compress/flate"
	"compress/gzip"
	"compress/lzw"
	"compress/zlib"
	"fmt"
	"io"
	"os"
	"strings"
	"time"
)

func splitmix(s *uint64) uint64 {
	*s += 0x9E3779B97F4A7C15
	z := *s
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9
	z = (z ^ (z >> 27)) * 0x94D049BB133111EB
	return z ^ (z >> 31)
}

var words = strings.Fields("the of and a to in is you that it he was for on are as with his they I at be this have from or one had by word but not what all were we when your can said there use an each which she do how collector pointer compress archive stream window symbol length distance block table entry header checksum data value")

func text(n int) []byte {
	var b bytes.Buffer
	state := uint64(42)
	for b.Len() < n {
		r := splitmix(&state)
		b.WriteString(words[r%64])
		if (r>>8)%13 == 0 {
			b.WriteString(".\n")
		} else {
			b.WriteString(" ")
		}
	}
	return b.Bytes()[:n]
}

func rate(f func(), n int, seconds float64) float64 {
	start := time.Now()
	calls := 0
	for time.Since(start).Seconds() < seconds {
		f()
		calls++
	}
	return float64(n) * float64(calls) / time.Since(start).Seconds() / 1e6
}

var sink int

func main() {
	what := os.Args[1]
	data := text(8 << 20)
	report := func(mbs float64, out int) {
		fmt.Printf("compress %s go MB/s=%.1f ratio=%.4f\n", what, mbs, float64(out)/float64(len(data)))
	}
	switch what {
	case "deflate-0", "deflate-1", "deflate-2", "deflate-3", "deflate-4", "deflate-5", "deflate-6", "deflate-7", "deflate-8", "deflate-9":
		level := int(what[len(what)-1] - '0')
		if len(os.Args) > 2 {
			// the input from a file, as bench_compress's deflate-<level> <variant> <path>
			c, err := os.ReadFile(os.Args[2])
			if err != nil {
				fmt.Fprintln(os.Stderr, err)
				os.Exit(2)
			}
			data = c
		}
		out := 0
		f := func() {
			var b bytes.Buffer
			w, _ := flate.NewWriter(&b, level)
			w.Write(data)
			w.Close()
			out = b.Len()
		}
		rate(f, len(data), 0.25)
		report(rate(f, len(data), 2), out)
	case "deflate-text", "deflate-short":
		n := len(data)
		if what == "deflate-short" {
			n = 256
		}
		t := data[:n]
		out := 0
		f := func() {
			var b bytes.Buffer
			w, _ := flate.NewWriter(&b, 6)
			w.Write(t)
			w.Close()
			out = b.Len()
		}
		rate(f, n, 0.25)
		fmt.Printf("compress %s go MB/s=%.1f ratio=%.4f\n", what, rate(f, n, 2), float64(out)/float64(n))
	case "inflate", "inflate-stored":
		level := 6
		if what == "inflate-stored" {
			level = flate.NoCompression
		}
		var b bytes.Buffer
		w, _ := flate.NewWriter(&b, level)
		w.Write(data)
		w.Close()
		c := b.Bytes()
		// the output in a buffer made by the call, as the C++ variants have it
		f := func() {
			r := flate.NewReader(bytes.NewReader(c))
			out := bytes.NewBuffer(make([]byte, 0, len(data)))
			n, _ := io.Copy(out, r)
			sink = int(n)
		}
		rate(f, len(data), 0.25)
		report(rate(f, len(data), 2), len(c))
	case "gunzip-stream", "gunzip-stream-stored":
		level := gzip.DefaultCompression
		if what == "gunzip-stream-stored" {
			level = gzip.NoCompression
		}
		var b bytes.Buffer
		w, _ := gzip.NewWriterLevel(&b, level)
		w.Write(data)
		w.Close()
		c := b.Bytes()
		buf := make([]byte, 65536)
		f := func() {
			r, _ := gzip.NewReader(bytes.NewReader(c))
			total := 0
			for {
				n, err := r.Read(buf)
				total += n
				if err != nil {
					break
				}
			}
			sink = total
		}
		rate(f, len(data), 0.25)
		report(rate(f, len(data), 2), len(c))
	default:
		if strings.HasPrefix(what, "stream-encode-") || strings.HasPrefix(what, "stream-decode-") {
			encode := what[7] == 'e'
			rest := what[14:]
			dash := strings.LastIndex(rest, "-")
			format, size := rest[:dash], rest[dash+1:]
			n := 0
			switch size {
			case "small":
				n = 256
			case "large":
				n = 1 << 20
			}
			if n == 0 {
				panic("unknown case " + what)
			}
			plain := data[:n]
			writer := func(b *bytes.Buffer) io.WriteCloser {
				switch format {
				case "flate":
					w, _ := flate.NewWriter(b, 6)
					return w
				case "zlib":
					return zlib.NewWriter(b)
				case "gzip":
					return gzip.NewWriter(b)
				case "lzw":
					return lzw.NewWriter(b, lzw.LSB, 8)
				}
				panic("unknown format " + format)
			}
			reader := func(r io.Reader) io.Reader {
				switch format {
				case "flate":
					return flate.NewReader(r)
				case "zlib":
					z, _ := zlib.NewReader(r)
					return z
				case "gzip":
					z, _ := gzip.NewReader(r)
					return z
				case "lzw":
					return lzw.NewReader(r, lzw.LSB, 8)
				}
				panic("unknown format " + format)
			}
			var pb bytes.Buffer
			pw := writer(&pb)
			pw.Write(plain)
			pw.Close()
			packed := pb.Bytes()
			buf := make([]byte, 65536)
			f := func() {
				if encode {
					var b bytes.Buffer
					w := writer(&b)
					w.Write(plain)
					w.Close()
					sink = b.Len()
				} else {
					r := reader(bytes.NewReader(packed))
					total := 0
					for {
						k, err := r.Read(buf)
						total += k
						if err != nil {
							break
						}
					}
					if total != n {
						panic(fmt.Sprintf("%s: %d bytes decoded of %d", what, total, n))
					}
					sink = total
				}
			}
			rate(f, n, 0.25)
			mbs := rate(f, n, 2)
			fmt.Printf("compress %s go MB/s=%.1f ratio=%.4f ns/op=%.0f\n", what, mbs, float64(len(packed))/float64(n), float64(n)*1000/mbs)
			return
		}
		panic("unknown case " + what)
	case "zip-open":
		var b bytes.Buffer
		zw := zip.NewWriter(&b)
		for i := 0; i < 10000; i++ {
			w, _ := zw.Create(fmt.Sprintf("dir/file-%d.txt", i))
			w.Write(data[i*7 : i*7+64])
		}
		zw.Close()
		z := b.Bytes()
		start := time.Now()
		opens := 0
		for time.Since(start).Seconds() < 2 {
			r, _ := zip.NewReader(bytes.NewReader(z), int64(len(z)))
			sink = len(r.File)
			opens++
		}
		fmt.Printf("compress zip-open go ms/open=%.3f entries=10000\n", time.Since(start).Seconds()*1000/float64(opens))
	case "zip-read":
		c, err := os.ReadFile(os.Args[2])
		if err != nil {
			panic(err)
		}
		zip.RegisterDecompressor(12, func(r io.Reader) io.ReadCloser { return io.NopCloser(bzip2.NewReader(r)) })
		zr, err := zip.NewReader(bytes.NewReader(c), int64(len(c)))
		if err != nil {
			panic(err)
		}
		total := 0
		for _, f := range zr.File {
			total += int(f.UncompressedSize64)
		}
		f := func() {
			got := 0
			for _, e := range zr.File {
				rc, err := e.Open()
				if err != nil {
					panic(err)
				}
				b, err := io.ReadAll(rc)
				if err != nil {
					panic(err)
				}
				rc.Close()
				got += len(b)
			}
			sink = got
		}
		rate(f, total, 0.25)
		fmt.Printf("compress zip-read go MB/s=%.1f ratio=%.4f\n", rate(f, total, 2), float64(len(c))/float64(total))
	case "zip-open-file":
		var b bytes.Buffer
		zw := zip.NewWriter(&b)
		for i := 0; i < 10000; i++ {
			w, _ := zw.Create(fmt.Sprintf("dir/file-%d.txt", i))
			w.Write(data[i*7 : i*7+64])
		}
		zw.Close()
		if err := os.WriteFile(os.Args[2], b.Bytes(), 0o644); err != nil {
			panic(err)
		}
		f, err := os.Open(os.Args[2])
		if err != nil {
			panic(err)
		}
		size := int64(b.Len())
		start := time.Now()
		opens := 0
		for time.Since(start).Seconds() < 2 {
			r, _ := zip.NewReader(f, size)
			sink = len(r.File)
			opens++
		}
		fmt.Printf("compress zip-open-file go ms/open=%.3f entries=10000\n", time.Since(start).Seconds()*1000/float64(opens))
		f.Close()
	case "archive-add-small", "archive-add-large":
		format := os.Args[2]
		small := what == "archive-add-small"
		var big []byte
		if !small {
			for len(big) < 64<<20 {
				big = append(big, data...)
			}
			big = big[:64<<20]
		}
		names := make([]string, 1000)
		for i := range names {
			names[i] = fmt.Sprintf("dir/file-%d.txt", i)
		}
		n := 1
		if small {
			n = 1000
		}
		piece := func(i int) []byte {
			if small {
				return data[i*64 : i*64+64]
			}
			return big
		}
		modified := time.Unix(1700000000, 0).UTC()
		f := func() {
			var b bytes.Buffer
			switch format {
			case "zip":
				zw := zip.NewWriter(&b)
				for i := 0; i < n; i++ {
					w, err := zw.CreateHeader(&zip.FileHeader{Name: names[i], Method: zip.Store, Modified: modified})
					if err != nil {
						panic(err)
					}
					if _, err := w.Write(piece(i)); err != nil {
						panic(err)
					}
				}
				if err := zw.Close(); err != nil {
					panic(err)
				}
			case "tar":
				tw := tar.NewWriter(&b)
				for i := 0; i < n; i++ {
					p := piece(i)
					if err := tw.WriteHeader(&tar.Header{Name: names[i], Mode: 0o644, Size: int64(len(p)), ModTime: modified, Typeflag: tar.TypeReg}); err != nil {
						panic(err)
					}
					if _, err := tw.Write(p); err != nil {
						panic(err)
					}
				}
				if err := tw.Close(); err != nil {
					panic(err)
				}
			default:
				panic("unknown format " + format)
			}
			sink = b.Len()
		}
		start := time.Now()
		for time.Since(start).Seconds() < 0.1 {
			f()
		}
		start = time.Now()
		calls := 0
		for time.Since(start).Seconds() < 0.5 {
			f()
			calls++
		}
		el := time.Since(start).Seconds()
		if small {
			fmt.Printf("compress %s-%s go ns/op=%.1f\n", what, format, el*1e9/float64(calls*n))
		} else {
			fmt.Printf("compress %s-%s go MB/s=%.1f\n", what, format, float64(len(big))*float64(calls)/el/1e6)
		}
	case "zip-add-file":
		path := os.Args[2]
		if err := os.WriteFile(path, data[:64], 0o644); err != nil {
			panic(err)
		}
		add := func() {
			var b bytes.Buffer
			zw := zip.NewWriter(&b)
			for i := 0; i < 1000; i++ {
				f, err := os.Open(path)
				if err != nil {
					panic(err)
				}
				st, err := f.Stat()
				if err != nil {
					panic(err)
				}
				h, _ := zip.FileInfoHeader(st)
				h.Method = zip.Store
				w, err := zw.CreateHeader(h)
				if err != nil {
					panic(err)
				}
				if _, err := io.Copy(w, f); err != nil {
					panic(err)
				}
				f.Close()
			}
			zw.Close()
			sink = b.Len()
		}
		start := time.Now()
		for time.Since(start).Seconds() < 0.1 {
			add()
		}
		start = time.Now()
		adds := 0
		for time.Since(start).Seconds() < 0.5 {
			add()
			adds += 1000
		}
		fmt.Printf("compress zip-add-file go ns/op=%.1f\n", float64(time.Since(start).Nanoseconds())/float64(adds))
		os.Remove(path)
	case "zip-read-file":
		zip.RegisterDecompressor(12, func(r io.Reader) io.ReadCloser { return io.NopCloser(bzip2.NewReader(r)) })
		zr, err := zip.OpenReader(os.Args[2])
		if err != nil {
			panic(err)
		}
		total := 0
		for _, f := range zr.File {
			total += int(f.UncompressedSize64)
		}
		st, _ := os.Stat(os.Args[2])
		f := func() {
			got := 0
			for _, e := range zr.File {
				rc, err := e.Open()
				if err != nil {
					panic(err)
				}
				b, err := io.ReadAll(rc)
				if err != nil {
					panic(err)
				}
				rc.Close()
				got += len(b)
			}
			sink = got
		}
		rate(f, total, 0.25)
		fmt.Printf("compress zip-read-file go MB/s=%.1f ratio=%.4f\n", rate(f, total, 2), float64(st.Size())/float64(total))
		zr.Close()
	case "tar-read":
		c, err := os.ReadFile(os.Args[2])
		if err != nil {
			panic(err)
		}
		whole, _ := io.ReadAll(bzip2.NewReader(bytes.NewReader(c)))
		buf := make([]byte, 65536)
		f := func() {
			r := tar.NewReader(bzip2.NewReader(bytes.NewReader(c)))
			total := 0
			for {
				if _, err := r.Next(); err != nil {
					break
				}
				total += 512
				for {
					n, err := r.Read(buf)
					total += n
					if err != nil {
						break
					}
				}
			}
			sink = total
		}
		rate(f, len(whole), 0.25)
		fmt.Printf("compress tar-read go MB/s=%.1f ratio=%.4f\n", rate(f, len(whole), 2), float64(len(c))/float64(len(whole)))
	}
}
