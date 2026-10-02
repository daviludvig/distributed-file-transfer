package main

import (
	"os"
	"path/filepath"
	"testing"
	"time"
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
		"receiver output":  "version=1\nname=a=b.txt\nsize=3072\ncrc32=4e25fceb\nblock_size=1024\nblocks_committed=0\nupdated_at=1790808863\n",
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

func TestListFilesClassifies(t *testing.T) {
	dir := t.TempDir()
	put := func(name string, body []byte) {
		if err := os.WriteFile(filepath.Join(dir, name), body, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	put("done.txt", []byte("hello"))
	put(".big.bin.4e25fceb.part", make([]byte, 1024))
	put(".big.bin.4e25fceb.meta", []byte("version=1\nname=big.bin\nsize=3072\n"))
	put(".big.bin.4e25fceb.meta.tmp", []byte("half"))
	put(".orphan.bin.00000000.part", make([]byte, 10)) // no .meta
	put(".lonely.bin.11111111.meta", []byte("version=1\nname=lonely.bin\nsize=1\n"))

	l, err := listFiles(dir)
	if err != nil {
		t.Fatal(err)
	}
	if len(l.Files) != 2 {
		t.Fatalf("want 2 entries, got %d: %+v", len(l.Files), l.Files)
	}
	big, done := l.Files[0], l.Files[1] // sorted by name
	if done.Name != "done.txt" || done.Status != "available" || done.BytesReceived != nil {
		t.Errorf("done.txt: %+v", done)
	}
	if big.Name != "big.bin" || big.Status != "transferring" || big.Size != 3072 ||
		big.BytesReceived == nil || *big.BytesReceived != 1024 ||
		big.Progress == nil || *big.Progress < 0.33 || *big.Progress > 0.34 {
		t.Errorf("big.bin: %+v", big)
	}
}

func TestListFilesStale(t *testing.T) {
	dir := t.TempDir()
	for _, n := range []string{"fresh", "old"} {
		base := filepath.Join(dir, "."+n+".bin.00000000")
		if err := os.WriteFile(base+".part", make([]byte, 10), 0o600); err != nil {
			t.Fatal(err)
		}
		meta := "version=1\nname=" + n + ".bin\nsize=100\n"
		if err := os.WriteFile(base+".meta", []byte(meta), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	// last write three minutes ago: past staleAfter
	past := time.Now().Add(-3 * time.Minute)
	if err := os.Chtimes(filepath.Join(dir, ".old.bin.00000000.part"), past, past); err != nil {
		t.Fatal(err)
	}

	l, err := listFiles(dir)
	if err != nil {
		t.Fatal(err)
	}
	got := map[string]string{}
	for _, f := range l.Files {
		got[f.Name] = f.Status
	}
	if got["fresh.bin"] != "transferring" || got["old.bin"] != "stale" {
		t.Errorf("statuses: %v", got)
	}
}
