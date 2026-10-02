package main

import (
	"os"
	"path/filepath"
	"testing"
)

func writeMeta(t *testing.T, body string) string {
	t.Helper()
	p := filepath.Join(t.TempDir(), "x.meta")
	if err := os.WriteFile(p, []byte(body), 0o600); err != nil {
		t.Fatal(err)
	}
	return p
}

func TestReadMetaAccepts(t *testing.T) {
	cases := map[string]string{
		// exactly what the receiver writes, with an '=' inside the name
		"receiver output": "version=1\nname=a=b.txt\nsize=3072\ncrc32=4e25fceb\nblock_size=1024\nblocks_committed=0\nupdated_at=1790808863\n",
		"no final newline": "version=1\nname=a=b.txt\nsize=3072",
		"unknown key":      "version=1\nname=a=b.txt\nfuture=1\nsize=3072\n",
	}
	for label, body := range cases {
		m, err := readMeta(writeMeta(t, body))
		if err != nil || m.Name != "a=b.txt" || m.Size != 3072 {
			t.Errorf("%s: got %+v, %v", label, m, err)
		}
	}
}

func TestReadMetaRejects(t *testing.T) {
	cases := map[string]string{
		"missing name":  "version=1\nsize=3\n",
		"other version": "version=2\nname=x\nsize=3\n",
		"bad size":      "version=1\nname=x\nsize=abc\n",
		"negative size": "version=1\nname=x\nsize=-1\n",
		"empty file":    "",
	}
	for label, body := range cases {
		if _, err := readMeta(writeMeta(t, body)); err == nil {
			t.Errorf("%s: expected an error", label)
		}
	}
	if _, err := readMeta(filepath.Join(t.TempDir(), "absent.meta")); err == nil {
		t.Error("absent file: expected an error")
	}
}
