package main

import (
	"errors"
	"fmt"
	"net/netip"
	"sort"
	"strings"
)

const local = "192.0.2.201"
const peer = "192.0.2.202"

type snapshot struct {
	defaults string
	routes   []string
}

// Darwin netstat abbreviates networks, e.g. 192.0.2 or 192.0/16.
func parse(table string) (snapshot, error) {
	var defaults, routes []string
	header := false
	for _, line := range strings.Split(table, "\n") {
		f := strings.Fields(line)
		if len(f) == 0 {
			continue
		}
		if !header {
			header = strings.HasPrefix(strings.Join(f, " "), "Destination Gateway Flags Netif")
			continue
		}
		if len(f) < 4 {
			return snapshot{}, errors.New("invalid route row")
		}
		if f[0] == "default" || f[0] == "0.0.0.0/0" {
			defaults = append(defaults, strings.Join(f[1:4], " "))
			continue
		}
		ip, bits, explicit := strings.Cut(f[0], "/")
		n := strings.Count(ip, ".")
		if n > 3 {
			return snapshot{}, errors.New("invalid IPv4 destination")
		}
		if !explicit {
			bits = fmt.Sprint(8 * (n + 1))
		}
		p, e := netip.ParsePrefix(ip + strings.Repeat(".0", 3-n) + "/" + bits)
		if e != nil || !p.Addr().Is4() {
			return snapshot{}, errors.New("unrecognized IPv4 route")
		}
		if p.Contains(netip.MustParseAddr(local)) || p.Contains(netip.MustParseAddr(peer)) {
			routes = append(routes, f[0]+" "+f[3])
		}
	}
	if len(defaults) == 0 {
		return snapshot{}, errors.New("no readable IPv4 default")
	}
	sort.Strings(defaults)
	return snapshot{strings.Join(defaults, "\n"), routes}, nil
}

func (s snapshot) check(base snapshot, name string) error {
	if s.defaults != base.defaults {
		return errors.New("IPv4 default changed")
	}
	found := false
	for _, r := range s.routes {
		if name == "" {
			return errors.New("test address route conflict or residue")
		}
		switch r {
		case peer + " " + name:
			found = true
		case local + " lo0", local + " " + name:
		default:
			return errors.New("unexpected test route")
		}
	}
	if name != "" && !found {
		return errors.New("missing peer route")
	}
	return nil
}
