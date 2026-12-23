package main

import "testing"

func TestChoices(t *testing.T) {
	p := profile{Sets: []choiceGroup{
		{"web", "select", []string{"video", "DIRECT"}},
		{"video", "select", []string{"DIRECT", "REJECT", "web"}},
	}}
	p.compile([]string{"DOMAIN-SUFFIX,example.org,web", "DST-PORT,80,REJECT", "MATCH,DIRECT"})
	req := `{"URL":"https://a.example.org","Picks":{"video":"REJECT"}}`
	if p.route(req) != -3 {
		t.Fatal("nested selection ignored")
	}
	if p.route(`{"URL":"https://a.example.org","Picks":{"video":"REJECT","web":"DIRECT"}}`) != -1 {
		t.Fatal("independent selections")
	}
	if p.route(`{"URL":"https://a.example.org","Picks":{"video":"web"}}`) != -3 {
		t.Fatal("cycle")
	}
	if p.route(`{"URL":"http://other.test"}`) != -3 {
		t.Fatal("port")
	}
	if p.route(`{"URL":"https://other.test"}`) != -1 {
		t.Fatal("catch all")
	}
}
