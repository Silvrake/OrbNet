package main

import "C"
import (
	"bytes"
	"context"
	"crypto/rand"
	"encoding/binary"
	clash "github.com/Dreamacro/clash/constant"
	"net"
	"time"
	"unsafe"
)

// The native mesh loop owns trial. Only the reader goroutine writes to rx.
type trialPacket struct {
	ip   uint32
	port int
	data []byte
}
type trialLink struct {
	conn net.PacketConn
	rx   chan trialPacket
}

var trial *trialLink

func publicUDP(ip net.IP) bool {
	ip = ip.To4()
	return ip != nil && ip.IsGlobalUnicast() && !ip.IsPrivate() && ip[0] != 0 && ip[0] < 224 &&
		!(ip[0] == 100 && ip[1]&192 == 64) && !(ip[0] == 198 && ip[1]&254 == 18)
}

func (t *trialLink) read() {
	buf := make([]byte, 65535)
	for {
		n, addr, err := t.conn.ReadFrom(buf)
		if err != nil {
			return
		}
		a, ok := addr.(*net.UDPAddr)
		if !ok || !publicUDP(a.IP) || n < 1 || n > 8192 {
			continue
		}
		p := trialPacket{binary.BigEndian.Uint32(a.IP.To4()), a.Port, append([]byte(nil), buf[:n]...)}
		select {
		case t.rx <- p:
		default:
		}
	}
}

//export trialStop
func trialStop() {
	if cancelSearch != nil {
		cancelSearch()
		cancelSearch = nil
		results = nil
	}
	if trial != nil {
		trial.conn.Close()
		trial = nil
	}
}

// Preflight only the STUN destinations already selected by the mesh.
// Keep the same association alive for the subsequent peer test.
type selection struct {
	index int
	conn  net.PacketConn
	score int
}

var results chan selection
var cancelSearch context.CancelFunc

func checkServer(ctx context.Context, proxy clash.Proxy, servers []*net.UDPAddr, i int) selection {
	bad := selection{index: i}
	link, err := proxy.ListenPacketContext(ctx, &clash.Metadata{NetWork: clash.UDP})
	if err != nil {
		return bad
	}
	keep := false
	defer func() {
		if !keep {
			link.Close()
		}
	}()
	req := make([]byte, 20)
	req[1] = 1
	binary.BigEndian.PutUint32(req[4:], 0x2112a442)
	buf := make([]byte, 4096)
	var mapped uint64
	score := 0
	seen := map[string]bool{}
	for round := 0; round < 2; round++ {
		if ctx.Err() != nil {
			return bad
		}
		if _, err = rand.Read(req[8:]); err != nil {
			return bad
		}
		ids := map[string]bool{}
		deadline := time.Now().Add(1500 * time.Millisecond)
		link.SetDeadline(deadline)
		for _, d := range servers {
			if _, err = link.WriteTo(req, d); err == nil {
				ids[d.String()] = true
			}
		}
		for len(ids) > 0 && time.Now().Before(deadline) {
			n, addr, err := link.ReadFrom(buf)
			if err != nil {
				break
			}
			if n < 20 || !ids[addr.String()] || !bytes.Equal(req[4:], buf[4:20]) {
				continue
			}
			value := binding(buf[:n])
			if value == 0 {
				continue
			}
			if mapped != 0 && mapped != value {
				return bad
			}
			mapped = value
			delete(ids, addr.String())
			seen[addr.String()] = true
			score++
		}
	}
	if score < 3 || len(seen) < 2 || ctx.Err() != nil {
		return bad
	}
	// The live reader must not inherit the final preflight deadline.
	if err := link.SetDeadline(time.Time{}); err != nil {
		return bad
	}
	keep = true
	return selection{i, link, score}
}

func binding(b []byte) uint64 {
	if len(b) < 20 || b[0] != 1 || b[1] != 1 {
		return 0
	}
	end := 20 + int(binary.BigEndian.Uint16(b[2:]))
	if end > len(b) {
		return 0
	}
	for pos := 20; pos+4 <= end; {
		typ := binary.BigEndian.Uint16(b[pos:])
		l := int(binary.BigEndian.Uint16(b[pos+2:]))
		pos += 4
		if pos+l > end {
			return 0
		}
		if (typ == 32 || typ == 1) && l == 8 && b[pos+1] == 1 {
			v := binary.BigEndian.Uint64(b[pos:]) & 0xffffffffffff
			if typ == 32 {
				v ^= 0x21122112a442
			}
			return v
		}
		pos += (l + 3) &^ 3
	}
	return 0
}

//export trialFind
func trialFind(dest *C.uint, count C.int) {
	trialStop()
	configLock.RLock()
	p := activeProfile
	configLock.RUnlock()
	var servers []*net.UDPAddr
	pairs := unsafe.Slice(dest, int(count)*2)
	for j := 0; j < len(pairs); j += 2 {
		ip := make(net.IP, 4)
		binary.BigEndian.PutUint32(ip, uint32(pairs[j]))
		if publicUDP(ip) && pairs[j+1] > 0 {
			servers = append(servers, &net.UDPAddr{IP: ip, Port: int(pairs[j+1])})
		}
	}
	ctx, cancel := context.WithCancel(context.Background())
	cancelSearch = cancel
	out := make(chan selection)
	results = out
	go func() {
		defer close(out)
		if p == nil || len(servers) < 2 {
			return
		}
		// Probe at most three user-configured UDP nodes at a time.
		for i := 0; i < len(p.nodes) && ctx.Err() == nil; {
			batch := make(chan selection, 3)
			size := 0
			for i < len(p.nodes) && size < 3 {
				idx := i
				i++
				proxy := p.nodes[idx]
				if !proxy.SupportUDP() || (proxy.Type() != clash.Shadowsocks && proxy.Type() != clash.Socks5) {
					continue
				}
				size++
				go func() {
					check, stop := context.WithTimeout(ctx, 7*time.Second)
					defer stop()
					batch <- checkServer(check, proxy, servers, idx)
				}()
			}
			best := selection{index: -1}
			for j := 0; j < size; j++ {
				r := <-batch
				if r.score > best.score {
					best, r = r, best
				}
				if r.conn != nil {
					r.conn.Close()
				}
			}
			if best.conn != nil {
				select {
				case out <- best:
				case <-ctx.Done():
					best.conn.Close()
					return
				}
			}
		}
	}()
}

//export trialPick
func trialPick(score *C.int) C.int {
	select {
	case s, ok := <-results:
		if !ok {
			return -1
		}
		if trial != nil {
			trial.conn.Close()
		}
		trial = &trialLink{s.conn, make(chan trialPacket, 128)}
		go trial.read()
		*score = C.int(s.score)
		return C.int(s.index)
	default:
		return -2
	}
}

//export trialSend
func trialSend(ip C.uint, port C.int, b unsafe.Pointer, n C.int) C.int {
	if trial == nil {
		return -1
	}
	dst := &net.UDPAddr{IP: net.IPv4(byte(ip>>24), byte(ip>>16), byte(ip>>8), byte(ip)), Port: int(port)}
	if !publicUDP(dst.IP) {
		return -2
	}
	trial.conn.SetWriteDeadline(time.Now().Add(250 * time.Millisecond))
	count, err := trial.conn.WriteTo(C.GoBytes(b, n), dst)
	if err != nil {
		return -1
	}
	return C.int(count)
}

//export trialRecv
func trialRecv(ip *C.uint, port *C.int, b unsafe.Pointer, n C.int) C.int {
	if trial == nil {
		return -1
	}
	select {
	case p := <-trial.rx:
		if len(p.data) > int(n) {
			return -1
		}
		*ip = C.uint(p.ip)
		*port = C.int(p.port)
		return C.int(copy(unsafe.Slice((*byte)(b), int(n)), p.data))
	default:
		return -1
	}
}
