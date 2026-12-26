// SPDX-License-Identifier: GPL-3.0-or-later

// Every object knows what it must contain. The heap is changed and checked all the time while the collector runs.
package main

import (
	"fmt"
	"os"
	"runtime"
	"runtime/debug"
	"strconv"
	"sync/atomic"
	"time"
)

type S struct {
	id   uint64
	l, r *S
	m    []uint32
	sum  uint64
}


var bad, objs, sinks atomic.Int64 // sinks: keeps the compiler from leaving out the big areas

func mix(x uint64) uint64 {
	x ^= x >> 31
	x *= 0x9e3779b97f4a7c15
	x ^= x >> 29
	x *= 0xbf58476d1ce4e5b9
	return x ^ x>>32
}
func complain(what string, a, b uint64) {
	if bad.Add(1) < 6 {
		fmt.Printf("WRONG %s: %x, expected %x\n", what, a, b)
	}
}

func leaf(id uint64) *S {
	s := &S{id: id}
	if s.l != nil || s.r != nil || s.m != nil || s.sum != 0 {
		complain("new object is not empty", s.sum, 0)
	}
	n := int(id%13) + 2
	s.m = make([]uint32, n)
	for i := range s.m {
		if s.m[i] != 0 {
			complain("new list is not empty", uint64(s.m[i]), 0)
		}
		s.m[i] = uint32(mix(id + uint64(i)))
	}
	s.sum = mix(id ^ 0x55)
	objs.Add(1)
	return s
}
func tree(id uint64, d int) *S {
	s := leaf(id)
	if d > 0 {
		s.l = tree(mix(id)|1, d-1)
		s.r = tree(mix(id)&^1, d-1)
	}
	return s
}
func check(s *S, id uint64, d int) {
	if s.id != id || s.sum != mix(id^0x55) || len(s.m) != int(id%13)+2 {
		complain("object", s.id, id)
		return
	}
	for i, v := range s.m {
		if v != uint32(mix(id+uint64(i))) {
			complain("list", uint64(v), uint64(uint32(mix(id+uint64(i)))))
			return
		}
	}
	if d > 0 {
		if s.l == nil || s.r == nil {
			complain("link", 0, id)
			return
		}
		check(s.l, mix(id)|1, d-1)
		check(s.r, mix(id)&^1, d-1)
	}
}
func work(g uint64, slots, depth int, end time.Time, done chan int) {
	t := make([]*S, slots)
	ids := make([]uint64, slots)
	r := mix(g + uint64(time.Now().UnixNano()))
	n := 0
	for ; time.Now().Before(end) && bad.Load() < 6; n++ {
		r = mix(r + 1)
		i := int(r % uint64(slots))
		ids[i] = r
		t[i] = tree(r, depth)
		for k := 0; k < 2; k++ {
			j := int(mix(r+uint64(k)) % uint64(slots))
			if t[j] != nil {
				check(t[j], ids[j], depth)
			}
		}
		if n%8 == 0 {
			a, b := int(mix(r+9)%uint64(slots)), int(mix(r+10)%uint64(slots))
			t[a], t[b] = t[b], t[a]
			ids[a], ids[b] = ids[b], ids[a]
		}
		if n%64 == 0 {
			b := make([]byte, 20000+r%300000)
			for q := 0; q < len(b); q += 997 {
				if b[q] != 0 {
					complain("big area", uint64(b[q]), 0)
				}
				b[q] = 255
			}
			sinks.Add(int64(b[len(b)-1]))
		}
	}
	for i := range t {
		if t[i] != nil {
			check(t[i], ids[i], depth)
		}
	}
	done <- n
}
func main() {
	arg := func(i, d int) int {
		if len(os.Args) > i {
			v, _ := strconv.Atoi(os.Args[i])
			return v
		}
		return d
	}
	ms, g, slots, depth, gc := arg(1, 5000), arg(2, 8), arg(3, 64), arg(4, 6), arg(5, 50)
	debug.SetGCPercent(gc)
	end := time.Now().Add(time.Duration(ms) * time.Millisecond)
	done := make(chan int)
	for i := range g {
		go work(uint64(i), slots, depth, end, done)
	}
	n := 0
	for range g {
		n += <-done
	}
	var m runtime.MemStats
	runtime.ReadMemStats(&m)
	fmt.Printf("goheap: %d wrong; %d rounds, %d objects, %d collections, heap %d MB\n",
		bad.Load(), n, objs.Load(), m.NumGC, m.HeapSys>>20)
	if bad.Load() != 0 {
		os.Exit(1)
	}
}
