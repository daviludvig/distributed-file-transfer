<!-- labels: area:common,type:feature -->
<!-- milestone: M0 — Foundation -->
<!-- depends: 01, 02 -->
# Packet codec: pack, unpack and validate

## Goal

A single module that turns a C struct into the 20-byte-header wire format of
PROTOCOL.md §2–§3 and back, with all validation in one place. Both processes
use it; neither touches raw bytes anywhere else.

## Scope

`src/common/protocol.h`:

```c
typedef struct {
    uint8_t  type;
    uint8_t  flags;
    uint16_t payload_len;
    uint32_t session_id;
    uint64_t seq;
    const uint8_t *payload;      /* borrowed, not owned */
} uft_packet;

/* Returns total datagram length, or -1 if payload_len > BLOCK_SIZE. */
ssize_t uft_pack(const uft_packet *p, uint8_t *out, size_t out_cap);

/* Validates length, payload_len consistency and CRC. Returns 0 or -UFT_E*. */
int uft_unpack(const uint8_t *in, size_t len, uft_packet *out);
```

Plus typed helpers for the variable payloads, so no caller does pointer
arithmetic on a HELLO:

```c
ssize_t uft_pack_hello(uint8_t *out, size_t cap, uint64_t size, uint32_t crc,
                       uint16_t block_size, const char *name);
int uft_parse_hello(const uft_packet *p, uft_hello *out);
/* ... same for hello_ack, fin_ack, err */
```

Rules:

- Every integer written with explicit byte shifts (`out[0] = v >> 24`, …). No
  `memcpy` of a struct, no `htonl` on a pointer cast — the point is that the
  wire format is independent of this machine's padding and endianness.
- `uft_pack` computes the CRC last, over the finished datagram with the CRC
  field zeroed.
- `uft_unpack` performs the validation sequence of PROTOCOL.md §2 in order and
  never writes to `out` on failure.
- `uft_parse_hello` rejects names containing `/`, `\0`, `.` or `..` as the whole
  name, and names longer than `MAX_NAME_LEN`. A receiver that trusts a
  client-supplied path writes wherever the client says — this check is the only
  thing standing between the assignment and a directory traversal.

## Acceptance criteria

- [ ] Round-trip test: pack then unpack every message type, all fields equal.
- [ ] Flipping any single bit of a packed datagram makes `uft_unpack` fail.
- [ ] Truncated datagrams (`len < HEADER_SIZE`, and header claiming more
      payload than present) are rejected without reading out of bounds — verify
      under `make DEBUG=1` (ASan).
- [ ] Names `../etc/passwd`, `a/b`, `..`, `` and a 300-byte name are all
      rejected with `BAD_REQUEST`.
- [ ] A hand-written hex dump of a HELLO in the test file matches what
      `uft_pack_hello` produces — this pins the wire format against accidental
      changes.

## Notes

Keep `payload` a borrowed pointer into the caller's receive buffer. The moment
this module starts allocating, the 32 KB budget in §9 becomes hard to reason
about.
