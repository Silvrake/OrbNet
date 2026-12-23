package main

import (
	"encoding/json"
	"net"
	"net/url"
	"strconv"
	"strings"
)

type choiceGroup struct {
	Name    string   `yaml:"name" json:"name"`
	Kind    string   `yaml:"type" json:"type"`
	Options []string `yaml:"proxies" json:"options"`
}
type rule struct {
	kind, value, target string
	network             *net.IPNet
}

func (p *profile) compile(lines []string) {
	p.byName = map[string]int{}
	for i, n := range p.nodes {
		p.byName[n.Name()] = i
	}
	for _, line := range lines {
		a := strings.Split(line, ",")
		if len(a) < 2 {
			continue
		}
		for i := range a {
			a[i] = strings.TrimSpace(a[i])
		}
		r := rule{kind: strings.ToUpper(a[0]), value: strings.ToLower(a[1])}
		if r.kind == "MATCH" {
			r.target = a[1]
		} else if len(a) >= 3 {
			r.target = a[2]
		} else {
			continue
		}
		switch r.kind {
		case "DOMAIN", "DOMAIN-SUFFIX", "DOMAIN-KEYWORD", "DST-PORT", "MATCH":
		case "IP-CIDR", "IP-CIDR6":
			_, r.network, _ = net.ParseCIDR(r.value)
			if r.network == nil {
				continue
			}
		default:
			continue
		}
		p.policy = append(p.policy, r)
	}
	p.Supported = len(p.policy)
}
func (p *profile) resolve(name string, picks map[string]string) int {
	for depth := 0; depth <= len(p.Sets); depth++ {
		if name == "DIRECT" {
			return -1
		}
		if name == "REJECT" {
			return -3
		}
		if i, ok := p.byName[name]; ok {
			return i
		}
		found := false
		for _, g := range p.Sets {
			if g.Name != name || g.Kind != "select" || len(g.Options) == 0 {
				continue
			}
			next := g.Options[0]
			for _, v := range g.Options {
				if v == picks[name] {
					next = v
					break
				}
			}
			name = next
			found = true
			break
		}
		if !found {
			break
		}
	}
	return -3
}
func (p *profile) route(raw string) int {
	var req struct {
		URL   string
		Picks map[string]string
	}
	if json.Unmarshal([]byte(raw), &req) != nil {
		return -3
	}
	u, e := url.Parse(req.URL)
	if e != nil {
		return -3
	}
	host := strings.TrimSuffix(strings.ToLower(u.Hostname()), ".")
	port := u.Port()
	if port == "" {
		if u.Scheme == "https" {
			port = "443"
		} else {
			port = "80"
		}
	}
	if _, e := strconv.Atoi(port); e != nil {
		return -3
	}
	ip := net.ParseIP(host)
	for _, r := range p.policy {
		ok := false
		switch r.kind {
		case "DOMAIN":
			ok = host == r.value
		case "DOMAIN-SUFFIX":
			ok = host == r.value || strings.HasSuffix(host, "."+r.value)
		case "DOMAIN-KEYWORD":
			ok = strings.Contains(host, r.value)
		case "DST-PORT":
			ok = port == r.value
		case "IP-CIDR", "IP-CIDR6":
			ok = ip != nil && r.network.Contains(ip)
		case "MATCH":
			ok = true
		}
		if ok {
			return p.resolve(r.target, req.Picks)
		}
	}
	return -3
}
