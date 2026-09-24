# Distributed File Transfer

INE5418 — Computação Distribuída — 2026/2 — Trabalho 1

| Name | Enrolment |
| --- | --- |
| Davi Ludvig Longen Machado | 23100473 |
| Clara Rosa Oliveira Gonçalves | 22103511 |
| Julia Macedo de Castro | 23250860 |

A file backup service built on UDP with the stop-and-wait algorithm. Three
programs: a client that uploads a file, an upload server that stores it, and a
web server that lists what the directory holds.

Transfers are resumable: if the client is interrupted, running the same command
again continues from where it stopped. Only Berkeley sockets and the C standard
library are used — no transfer library, and no `system()`, `popen()` or `exec()`.

The wire protocol is specified in [docs/PROTOCOL.md](docs/PROTOCOL.md).

## Build

Requires GCC with C11, GNU Make, and Go 1.21+ for the web server.

```sh
make              # build/sender and build/receiver
make web          # build/fileserver
make DEBUG=1      # same binaries with AddressSanitizer
make clean
```

## Run

```sh
# terminal 1 — upload server
./build/receiver -p 9000 -d /tmp/uploads

# terminal 2 — web server
./build/fileserver -p 8090 -d /tmp/uploads

# terminal 3 — client
./build/sender 127.0.0.1 /path/to/file.txt
curl -s localhost:8090/files
```

| Program | Arguments | Defaults |
| --- | --- | --- |
| `sender` | `<server-ipv4> <file>` `[-p PORT]` | port 9000 |
| `receiver` | `[-p PORT] [-d DIRECTORY]` | port 9000, `$HOME` |
| `fileserver` | `-d DIRECTORY` `[-p PORT]` | port 8090 |

## Testing helpers

Both C programs read these environment variables:

| Variable | Effect |
| --- | --- |
| `UFT_LOG_LEVEL` | `error`, `warn`, `info` (default) or `debug` |
| `UFT_DROP_RATE` | probability 0.0–1.0 of discarding an outgoing datagram |
| `UFT_CORRUPT_RATE` | probability of flipping one bit before sending |

```sh
UFT_DROP_RATE=0.3 ./build/sender 127.0.0.1 /path/to/file.txt
```
