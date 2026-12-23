package main

import (
	"net"
	"testing"
)

func TestTrialDestinations(t *testing.T) {
	for _, ip := range []string{"127.0.0.1", "10.0.0.26", "172.20.1.2", "192.168.1.1", "100.96.0.4", "169.254.1.2", "224.0.0.1", "255.255.255.255", "::1"} {
		if publicUDP(net.ParseIP(ip)) {
			t.Fatalf("non-public %s", ip)
		}
	}
	if !publicUDP(net.ParseIP("1.1.1.1")) {
		t.Fatal("public rejected")
	}
}

func TestTrialMapping(t *testing.T) {
	pkt := []byte{1, 1, 0, 12, 33, 18, 164, 66, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 8, 0, 1, 0x12, 0x34, 1, 2, 3, 4}
	if binding(pkt) != 0x123401020304 {
		t.Fatal("mapped address")
	}
	for i := range pkt {
		if binding(pkt[:i]) != 0 {
			t.Fatal("truncated packet")
		}
	}
	pkt[21] = 32
	for i, v := range []byte{33, 18, 33, 18, 164, 66} {
		pkt[26+i] ^= v
	}
	if binding(pkt) != 0x123401020304 {
		t.Fatal("xor address")
	}
	pkt[25] = 2
	if binding(pkt) != 0 {
		t.Fatal("unexpected address family")
	}
}
