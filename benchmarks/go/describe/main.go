// Same shape as benchmarks/encoding/describe.cpp: the work Go's standard
// library has of the tools over describe, over the same tree.
//   describe [op=equal] [people=1000] [count]
// ops: equal (reflect.DeepEqual of two equal trees made apart), cbor_encode
// (encoding/gob's Encode of the tree into a new Encoder: the type is sent
// each time, as a self-contained encoding must), cbor_decode (gob's Decode of
// those bytes into a new tree). Go has no deep hash, clone, field diff,
// validation or a debug text through pointers.
// Prints nanoseconds per tree.
package main

import (
	"bytes"
	"encoding/gob"
	"fmt"
	"os"
	"reflect"
	"strconv"
	"time"
)

type Person struct {
	Name    string
	Age     int32
	Salary  float64
	Skills  []string
	Reports []*Person
}

func makePerson(i int) *Person {
	n := strconv.Itoa(i)
	return &Person{
		Name:   "Person number " + n,
		Age:    int32(20 + i%60),
		Salary: 3000 + float64(i)*1.5,
		Skills: []string{"c++", "skill " + n, "go"},
	}
}

func tree(people int) *Person {
	root := makePerson(0)
	i := 1
	for m := 0; m < 10; m++ {
		boss := makePerson(i)
		i++
		for r := 0; r < people/10; r++ {
			boss.Reports = append(boss.Reports, makePerson(i))
			i++
		}
		root.Reports = append(root.Reports, boss)
	}
	return root
}

var sink int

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

func encode(p *Person) []byte {
	var b bytes.Buffer
	if err := gob.NewEncoder(&b).Encode(p); err != nil {
		panic(err)
	}
	return b.Bytes()
}

func main() {
	op := "equal"
	if len(os.Args) > 1 {
		op = os.Args[1]
	}
	people := 1000
	if len(os.Args) > 2 {
		people, _ = strconv.Atoi(os.Args[2])
	}
	count := 2000000/people + 1
	if len(os.Args) > 3 {
		count, _ = strconv.Atoi(os.Args[3])
	}
	a := tree(people)
	b := tree(people)
	var ns float64
	switch op {
	case "equal":
		ns = timed(count, func() {
			if reflect.DeepEqual(a, b) {
				sink++
			}
		})
	case "cbor_encode":
		ns = timed(count, func() { sink += len(encode(a)) })
	case "cbor_decode":
		data := encode(a)
		ns = timed(count, func() {
			var out *Person
			if err := gob.NewDecoder(bytes.NewReader(data)).Decode(&out); err != nil {
				panic(err)
			}
			sink += len(out.Reports)
		})
	default:
		fmt.Fprintf(os.Stderr, "describe: no op called %s\n", op)
		os.Exit(2)
	}
	fmt.Printf("go op=%s people=%d count=%d ns/op=%.0f\n", op, people, count, ns)
}
