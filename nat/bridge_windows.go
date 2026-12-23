package main

import "C"
import (
	"encoding/binary"
	"net/netip"
	"runtime"
	"unsafe"

	"golang.org/x/sys/windows"
)

var (
	iphlp      = windows.NewLazySystemDLL("iphlpapi.dll")
	createEcho = iphlp.NewProc("IcmpCreateFile")
	sendEcho   = iphlp.NewProc("IcmpSendEcho2Ex")
	closeEcho  = iphlp.NewProc("IcmpCloseHandle")
	engines    = map[netip.Addr]*gateway{}
	replies    = make(chan []byte, 1024)
)

// Synchronous IP Helper requests run only in bounded workers. The reply must
// come from the intended host; an ICMP error never becomes an echo reply.
func windowsEcho(lan, dst netip.Addr, payload []byte, ttl byte) bool {
	h, _, _ := createEcho.Call()
	if h == 0 || h == ^uintptr(0) {
		return false
	}
	defer closeEcho.Call(h)
	var opts struct {
		ttl, tos, flags, size byte
		data                  uintptr
	}
	opts.ttl = ttl
	reply := make([]byte, 64+len(payload))
	src := binary.LittleEndian.Uint32(lan.AsSlice())
	target := binary.LittleEndian.Uint32(dst.AsSlice())
	n, _, _ := sendEcho.Call(h, 0, 0, 0, uintptr(src), uintptr(target), uintptr(unsafe.Pointer(unsafe.SliceData(payload))), uintptr(len(payload)), uintptr(unsafe.Pointer(&opts)), uintptr(unsafe.Pointer(&reply[0])), uintptr(len(reply)), 2000)
	runtime.KeepAlive(payload)
	return n > 0 && binary.LittleEndian.Uint32(reply) == target && binary.LittleEndian.Uint32(reply[4:]) == 0 && int(binary.LittleEndian.Uint16(reply[12:])) == len(payload)
}

//export OrbNatInput
func OrbNatInput(lan, p unsafe.Pointer, n, mtu C.int) C.int {
	if n < 20 || n > 2048 || mtu < 576 || mtu > 2048 {
		return 0
	}
	addr := netip.AddrFrom4(*(*[4]byte)(lan))
	g := engines[addr]
	if g == nil {
		if len(engines) >= 16 {
			return 0
		}
		g = newGateway(addr, uint32(mtu), replies)
		if g == nil {
			return 0
		}
		g.echo = windowsEcho
		engines[addr] = g
	}
	if g.inject(C.GoBytes(p, n)) {
		return 1
	}
	return 0
}

//export OrbNatRead
func OrbNatRead(p unsafe.Pointer, capacity C.int) C.int {
	select {
	case b := <-replies:
		if len(b) > int(capacity) {
			return -1
		}
		return C.int(copy(unsafe.Slice((*byte)(p), int(capacity)), b))
	default:
		return 0
	}
}

//export OrbNatReset
func OrbNatReset() {
	for _, g := range engines {
		g.close()
	}
	clear(engines)
	replies = make(chan []byte, 1024)
}
