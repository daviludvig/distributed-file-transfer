/*
 * INE5418 - Distributed Computing - 2026/2
 * Assignment 1: Distributed File Transfer
 *
 * Davi Ludvig Longen Machado    (23100473)
 * Clara Rosa Oliveira Goncalves (22103511)
 * Julia Macedo de Castro        (23250860)
 *
 * Read-only view of the receiver's directory. It shares no socket and no IPC
 * with the receiver: the filesystem layout is the interface.
 */
package main

import (
	"bufio"
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"time"
)

type FileInfo struct {
	Name          string   `json:"name"`
	Size          int64    `json:"size"`
	Status        string   `json:"status"`
	BytesReceived *int64   `json:"bytes_received,omitempty"`
	Progress      *float64 `json:"progress,omitempty"`
	ModifiedAt    int64    `json:"modified_at,omitempty"`
}

type Listing struct {
	Directory   string     `json:"directory"`
	GeneratedAt int64      `json:"generated_at"`
	Files       []FileInfo `json:"files"`
}

// staleAfter is 2 x UFT_SESSION_IDLE_S (src/common/protocol.h); keep the two
// in step. A .part untouched for longer has no live session behind it.
const staleAfter = 2 * 60 * time.Second

// metaInfo is what the webserver takes from a .meta sidecar
// Progress and liveness come from the .part itself
type metaInfo struct {
	Name string
	Size int64
}

// readMeta parses a .meta sidecar. Each line is key=value, split on the first
// '=' because a file name may itself contain '='. Unknown keys are ignored, so
// a newer receiver can add fields. A missing key or another version is an
// error: the caller skips the entry rather than report half of it.
func readMeta(path string) (metaInfo, error) {
	f, err := os.Open(path)
	if err != nil {
		return metaInfo{}, err
	}
	defer f.Close()

	kv := make(map[string]string)
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		if k, v, ok := strings.Cut(sc.Text(), "="); ok {
			kv[k] = v
		}
	}
	if err := sc.Err(); err != nil {
		return metaInfo{}, err
	}

	if kv["version"] != "1" {
		return metaInfo{}, fmt.Errorf("%s: unsupported version %q", path, kv["version"])
	}
	name := kv["name"]
	if name == "" {
		return metaInfo{}, fmt.Errorf("%s: missing name", path)
	}
	size, err := strconv.ParseInt(kv["size"], 10, 64)
	if err != nil || size < 0 {
		return metaInfo{}, fmt.Errorf("%s: bad size %q", path, kv["size"])
	}
	return metaInfo{Name: name, Size: size}, nil
}

// inProgress describes an upload from its .part and .meta pair. The .meta
// gives the identity (name, declared size); the .part gives the progress,
// because its size grows with every block written in order.
func inProgress(dir, partName string) (FileInfo, bool) {
	partPath := filepath.Join(dir, partName)
	meta, err := readMeta(strings.TrimSuffix(partPath, ".part") + ".meta")
	if err != nil {
		return FileInfo{}, false // no usable .meta: skip rather than guess
	}
	st, err := os.Stat(partPath)
	if err != nil {
		return FileInfo{}, false // published under its final name meanwhile
	}

	received := min(st.Size(), meta.Size)
	progress := 0.0
	if meta.Size > 0 {
		progress = float64(received) / float64(meta.Size)
	}

	// The child writes the .part on every block and gives up after
	// SESSION_IDLE_S of silence. Twice that without a write means no session
	// is behind this upload any more: it only waits for a resume.
	status := "transferring"
	if time.Since(st.ModTime()) > staleAfter {
		status = "stale"
	}

	return FileInfo{
		Name:          meta.Name,
		Size:          meta.Size,
		Status:        status,
		BytesReceived: &received,
		Progress:      &progress,
		ModifiedAt:    st.ModTime().Unix(),
	}, true
}

func listFiles(dir string) (*Listing, error) {
	entries, err := os.ReadDir(dir)
	if err != nil {
		return nil, err
	}

	// Never nil: a nil slice marshals to `null` and breaks naive clients.
	files := make([]FileInfo, 0, len(entries))

	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		name := e.Name()

		// The receiver hides everything in flight behind a leading dot
		if strings.HasPrefix(name, ".") {
			if strings.HasSuffix(name, ".part") {
				if fi, ok := inProgress(dir, name); ok {
					files = append(files, fi)
				}
			}
			continue
		}

		info, err := e.Info()
		if err != nil {
			continue // raced with a rename; skip rather than report a lie
		}

		files = append(files, FileInfo{
			Name:       name,
			Size:       info.Size(),
			Status:     "available",
			ModifiedAt: info.ModTime().Unix(),
		})
	}

	sort.Slice(files, func(i, j int) bool { return files[i].Name < files[j].Name })

	return &Listing{
		Directory:   dir,
		GeneratedAt: time.Now().Unix(),
		Files:       files,
	}, nil
}

func writeJSON(w http.ResponseWriter, status int, body any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	if err := json.NewEncoder(w).Encode(body); err != nil {
		log.Printf("encoding response: %v", err)
	}
}

func writeError(w http.ResponseWriter, status int, msg string) {
	writeJSON(w, status, map[string]string{"error": msg})
}

func main() {
	dir := flag.String("d", "", "directory to serve (required)")
	port := flag.Int("p", 8090, "listen port")
	flag.Parse()

	if *dir == "" {
		log.Fatal("-d DIRECTORY is required")
	}
	if st, err := os.Stat(*dir); err != nil || !st.IsDir() {
		log.Fatalf("not a readable directory: %s", *dir)
	}

	mux := http.NewServeMux()

	mux.HandleFunc("/files", func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()

		if r.Method != http.MethodGet {
			w.Header().Set("Allow", "GET")
			writeError(w, http.StatusMethodNotAllowed, "only GET is supported")
			log.Printf("%s /files 405 %s", r.Method, time.Since(start))
			return
		}

		listing, err := listFiles(*dir)
		if err != nil {
			writeError(w, http.StatusInternalServerError, err.Error())
			log.Printf("GET /files 500 %s: %v", time.Since(start), err)
			return
		}

		writeJSON(w, http.StatusOK, listing)
		log.Printf("GET /files 200 %s (%d entries)", time.Since(start), len(listing.Files))
	})

	// Go's default 404 is HTML; ours stays JSON so clients parse one format.
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		writeError(w, http.StatusNotFound, "unknown endpoint; try GET /files")
	})

	addr := fmt.Sprintf(":%d", *port)
	log.Printf("serving %s on %s", *dir, addr)
	log.Fatal(http.ListenAndServe(addr, mux))
}
