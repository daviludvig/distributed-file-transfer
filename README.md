# Distributed File Transfer

A file backup service built on UDP. A command-line client uploads files of up
to 1 GB to an upload server, reliably: blocks are sent with stop-and-wait,
retransmitted when lost, checked with CRC-32, and the whole file is verified
before it appears under its final name. An interrupted upload resumes where it
stopped, several clients are served at once (one process per session), and a
small web server reports which files are stored and which are still arriving.
The client and the upload server are written in C with Berkeley sockets only;
the web server is written in Go.

INE5418 — Computação Distribuída — 2026/2

- Davi Ludvig Longen Machado (23100473)
- Clara Rosa Oliveira Gonçalves (22103511)
- Julia Macedo de Castro (23250860)

## Build

```sh
make        # build/sender and build/receiver (needs gcc and make)
make web    # build/fileserver (needs Go)
```

## Run

```sh
mkdir -p /tmp/uploads

# terminal 1: upload server (defaults: port 9000, directory $HOME)
./build/receiver -p 9000 -d /tmp/uploads

# terminal 2: web server
./build/fileserver -p 8090 -d /tmp/uploads

# terminal 3: send a file, then list the directory
./build/sender 127.0.0.1 /path/to/file -p 9000
curl localhost:8090/files
```

If the sender is interrupted, run the same command again: it continues from
where it stopped.

## Test

```sh
make test            # every test, about 2.5 minutes
tests/run.sh --all   # also the 1 GiB upload (about 75 s more)
```
