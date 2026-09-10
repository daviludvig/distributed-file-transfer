<!-- labels: area:web,type:feature -->
<!-- milestone: M3 — Web server -->
<!-- depends: 10 -->
# Web server: `GET /files`

## Goal

The third program: a REST endpoint that lists the receiver's directory with each
file's transfer status, reading only the filesystem (PROTOCOL.md §8).

## Scope

Go, standard library only (`net/http`, `encoding/json`, `bufio`, `os`). No
framework — the endpoint is one handler and a directory walk, and a dependency
here is pure cost at defence time.

```
fileserver -d DIRECTORY [-p PORT]
defaults: PORT=8080, required: -d
```

`GET /files` → `200 application/json`:

```json
{
  "directory": "/home/lud/uploads",
  "generated_at": 1757462400,
  "files": [
    { "name": "report.pdf", "size": 1073741824, "status": "available",
      "modified_at": 1757462000 },
    { "name": "video.mp4", "size": 524288000, "status": "transferring",
      "bytes_received": 46206976, "progress": 0.088, "updated_at": 1757462400 }
  ]
}
```

Classification rules:

- Regular file, no leading dot → `available`, size from `Stat`.
- `.<name>.<crc>.part` with a sibling `.meta` → `transferring`; take `name` and
  `size` from the meta, `bytes_received = min(blocks_committed * block_size,
  size)`.
- `.part` whose meta `updated_at` is older than `2 * SESSION_IDLE_S` → `stale`.
- `.part` without a parseable `.meta` → skip it entirely rather than emit a
  half-populated entry.
- Never list `.meta` files or the `.tmp` files from `meta_store`.

Other behaviour:

- Any method other than `GET` → `405` with an `Allow` header.
- Any path other than `/files` → `404` with a JSON body, not Go's default HTML.
- Directory unreadable → `500` with a JSON error, and log it.
- Empty directory → `200` with `"files": []`, never `null`. Initialise the
  slice with `make([]FileInfo, 0)`; a nil slice marshals to `null` and breaks
  naive clients.
- Sort by name so the output is stable across requests.
- Log one line per request: method, path, status, duration.

## Acceptance criteria

- [ ] `curl -s localhost:8080/files | jq` is valid JSON in all four states:
      empty directory, one available file, one in-flight transfer, one stale.
- [ ] Polling `/files` every 200 ms during a 500 MB upload shows `progress`
      increasing monotonically and flipping to `available` exactly once the
      transfer completes — never both entries at once, never a gap.
- [ ] Concurrent `curl` requests during an active transfer never return a
      partially written file under `available` (this is what the atomic rename
      in issue #09 buys).
- [ ] `go vet ./...` is clean and the binary builds with `make web`.
- [ ] Works with the receiver's directory mounted read-only — the web server
      must never write.

## Notes

The interesting design point, and the one to make at the defence: the web server
shares no memory, no socket and no IPC with the receiver. The filesystem layout
*is* the interface. That is why `.part`/`.meta` naming is specified in the
protocol document rather than left to the receiver's implementation.

Go must be installed on the defence machine — it is not currently on this one.
Note the version in the README and consider committing the built binary's build
instructions clearly, since a failed `go build` in the lab is an avoidable way
to lose points.
