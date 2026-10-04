/*
 * Unit test for common/protocol.c, the packet codec: round trips of every
 * message type, rejection of corrupted, truncated and malformed datagrams,
 * the name rules of HELLO, and a hand-written HELLO that pins the wire format.
 * Built and run by `make unit` (and `make test`); `make DEBUG=1 unit` runs it
 * under AddressSanitizer, which turns any out-of-bounds read into a failure.
 */
#include "common/protocol.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(int cond, const char *what)
{
    printf("  [%s] %s\n", cond ? "OK" : "FAIL", what);
    if (!cond) failures++;
}

/* Packs a generic packet and unpacks it back. 1 if every field survived. */
static int round_trip(uint8_t type, uint32_t sid, uint64_t seq,
                      const uint8_t *payload, uint16_t plen)
{
    uft_packet in = { .type = type, .flags = 0, .payload_len = plen,
                      .session_id = sid, .seq = seq, .payload = payload };
    uint8_t buf[UFT_MAX_DATAGRAM];
    ssize_t n = uft_pack(&in, buf, sizeof buf);
    uft_packet out;
    if (n != UFT_HEADER_SIZE + plen || uft_unpack(buf, (size_t)n, &out) != 0)
        return 0;
    return out.type == type && out.session_id == sid && out.seq == seq &&
           out.payload_len == plen &&
           (plen == 0 ? out.payload == NULL : memcmp(out.payload, payload, plen) == 0);
}

/* A HELLO whose name bytes are given raw, bypassing uft_pack_hello's own
 * checks, so the receiver-side parser can be fed anything a client could. */
static int parse_raw_hello(const uint8_t *name, uint16_t nlen, uft_hello *h)
{
    uint8_t payload[16 + 400] = { 0 };
    payload[12] = 0x04;                       /* block_size 1024 */
    payload[14] = (uint8_t)(nlen >> 8);
    payload[15] = (uint8_t)nlen;
    memcpy(payload + 16, name, nlen);
    uft_packet p = { .type = UFT_HELLO, .payload_len = (uint16_t)(16 + nlen),
                     .payload = payload };
    uint8_t buf[UFT_MAX_DATAGRAM];
    uft_packet q;
    ssize_t n = uft_pack(&p, buf, sizeof buf);
    if (n < 0 || uft_unpack(buf, (size_t)n, &q) != 0) return -100;
    return uft_parse_hello(&q, h);
}

int main(void)
{
    uint8_t buf[UFT_MAX_DATAGRAM];
    uft_packet p;
    ssize_t n;

    printf("== round trip of every message type\n");
    uint8_t block[UFT_BLOCK_SIZE];
    for (size_t i = 0; i < sizeof block; i++) block[i] = (uint8_t)(i * 7 + 3);
    check(round_trip(UFT_DATA, 0xdeadbeef, 1048575, block, UFT_BLOCK_SIZE),
          "DATA, full 1024-byte block, seq of the last block of 1 GB");
    check(round_trip(UFT_DATA, 7, 3, block, 1), "DATA, 1-byte last block");
    check(round_trip(UFT_ACK, 7, (uint64_t)1 << 40, NULL, 0), "ACK, 64-bit seq");
    check(round_trip(UFT_FIN, 7, 0, NULL, 0), "FIN of an empty file (seq 0)");
    uint8_t status[2] = { 0, 0 };
    check(round_trip(UFT_FIN_ACK, 7, 12, status, 2), "FIN_ACK with status 0");

    uft_hello h = { .file_size = 1073741824, .file_crc32 = 0xa1b2c3d4,
                    .block_size = 1024, .name = "relat\xc3\xb3rio final.pdf" };
    uft_hello h2;
    n = uft_pack_hello(buf, sizeof buf, &h);
    check(n > 0 && uft_unpack(buf, (size_t)n, &p) == 0 && p.session_id == 0 &&
          uft_parse_hello(&p, &h2) == 0 && h2.file_size == h.file_size &&
          h2.file_crc32 == h.file_crc32 && h2.block_size == h.block_size &&
          strcmp(h2.name, h.name) == 0,
          "HELLO, UTF-8 name with a space, 1 GiB, session_id 0");

    uft_hello_ack a = { .session_id = 0x8a915654, .data_port = 32873,
                        .block_size = 1024, .resume_from = 384768 };
    uft_hello_ack a2;
    n = uft_pack_hello_ack(buf, sizeof buf, &a);
    check(n > 0 && uft_unpack(buf, (size_t)n, &p) == 0 &&
          p.session_id == a.session_id && uft_parse_hello_ack(&p, &a2) == 0 &&
          a2.session_id == a.session_id && a2.data_port == a.data_port &&
          a2.block_size == a.block_size && a2.resume_from == a.resume_from,
          "HELLO_ACK, every field");

    uint16_t code = 0;
    char msg[64];
    n = uft_pack_err(buf, sizeof buf, 0x1234, UFT_ERR_SESSION_BUSY, "busy");
    check(n > 0 && uft_unpack(buf, (size_t)n, &p) == 0 && p.session_id == 0x1234 &&
          uft_parse_err(&p, &code, msg, sizeof msg) == 0 &&
          code == UFT_ERR_SESSION_BUSY && strcmp(msg, "busy") == 0,
          "ERR, code, message and session_id");

    printf("== ERR edge cases\n");
    char longmsg[2000];
    memset(longmsg, 'x', sizeof longmsg - 1);
    longmsg[sizeof longmsg - 1] = '\0';
    n = uft_pack_err(buf, sizeof buf, 1, UFT_ERR_IO, longmsg);
    check(n == UFT_MAX_DATAGRAM && uft_unpack(buf, (size_t)n, &p) == 0 &&
          p.payload_len == UFT_BLOCK_SIZE,
          "a message longer than a block is cut, not refused");
    char tiny[5];
    check(uft_parse_err(&p, &code, tiny, sizeof tiny) == 0 && strcmp(tiny, "xxxx") == 0,
          "a small output buffer gets a terminated prefix");
    uint8_t lying[4 + 3] = { 0, 3, 0, 9, 'a', 'b', 'c' };  /* says 9, has 3 */
    uft_packet e = { .type = UFT_ERR, .payload_len = sizeof lying, .payload = lying };
    check(uft_parse_err(&e, &code, msg, sizeof msg) == UFT_E_PAYLOAD,
          "msg_len larger than the bytes present -> rejected");

    printf("== pack refuses what does not fit\n");
    uft_packet over = { .type = UFT_DATA, .payload_len = UFT_BLOCK_SIZE + 1,
                        .payload = block };
    check(uft_pack(&over, buf, sizeof buf) == -1, "payload of 1025 bytes -> -1");
    uft_packet fits = { .type = UFT_DATA, .payload_len = 100, .payload = block };
    check(uft_pack(&fits, buf, UFT_HEADER_SIZE + 99) == -1, "buffer one byte short -> -1");

    printf("== corrupted, truncated and malformed datagrams\n");
    uint8_t data[64];
    memset(data, 0xab, sizeof data);
    uft_packet d = { .type = UFT_DATA, .session_id = 99, .seq = 5,
                     .payload_len = sizeof data, .payload = data };
    ssize_t dlen = uft_pack(&d, buf, sizeof buf);
    int every_flip_caught = 1;
    for (ssize_t byte = 0; byte < dlen; byte++) {
        for (int bit = 0; bit < 8; bit++) {
            buf[byte] ^= (uint8_t)(1u << bit);
            if (uft_unpack(buf, (size_t)dlen, &p) == 0) every_flip_caught = 0;
            buf[byte] ^= (uint8_t)(1u << bit);
        }
    }
    char what[96];
    snprintf(what, sizeof what, "each of the %zd single-bit flips is rejected", dlen * 8);
    check(every_flip_caught, what);
    check(uft_unpack(buf, (size_t)dlen, &p) == 0, "and the original still unpacks");

    int every_short = 1;
    for (size_t len = 0; len < UFT_HEADER_SIZE; len++)
        if (uft_unpack(buf, len, &p) != UFT_E_SHORT) every_short = 0;
    check(every_short, "0 to 19 bytes -> UFT_E_SHORT");
    check(uft_unpack(buf, (size_t)dlen - 1, &p) == UFT_E_LENGTH,
          "header claims one byte more than present -> UFT_E_LENGTH");
    check(uft_unpack(buf, UFT_HEADER_SIZE, &p) == UFT_E_LENGTH,
          "header alone, payload missing -> UFT_E_LENGTH");

    uint8_t huge[UFT_HEADER_SIZE] = { UFT_DATA, 0, 0x04, 0x01 };  /* payload_len 1025 */
    check(uft_unpack(huge, sizeof huge, &p) == UFT_E_LENGTH,
          "payload_len above 1024 -> UFT_E_LENGTH, nothing read past the header");

    uft_packet bad_type = { .type = 0x2a, .payload_len = 0 };
    n = uft_pack(&bad_type, buf, sizeof buf);
    check(uft_unpack(buf, (size_t)n, &p) == UFT_E_TYPE, "unknown type 0x2a -> UFT_E_TYPE");

    uft_packet sentinel = { .type = 0x77, .session_id = 0x5555, .seq = 77 };
    p = sentinel;
    buf[3] ^= 1;
    uft_unpack(buf, (size_t)n, &p);
    check(p.type == sentinel.type && p.session_id == sentinel.session_id &&
          p.seq == sentinel.seq && p.payload == NULL,
          "a rejected datagram leaves the output untouched");

    printf("== HELLO names the receiver must refuse\n");
    uft_hello out;
    struct { const char *name; uint16_t len; const char *what; } bad[] = {
        { "../etc/passwd", 13, "../etc/passwd" },
        { "a/b", 3, "a/b" },
        { "..", 2, ".." },
        { ".", 1, "." },
        { "", 0, "empty name" },
        { "a\nblocks_committed=9", 20, "newline (would forge a .meta line)" },
        { "a\x7f", 2, "DEL (0x7f)" },
        { "a\0b", 3, "NUL inside the name" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        check(parse_raw_hello((const uint8_t *)bad[i].name, bad[i].len, &out) == UFT_E_PAYLOAD,
              bad[i].what);
    uint8_t name300[300];
    memset(name300, 'a', sizeof name300);
    check(parse_raw_hello(name300, 300, &out) == UFT_E_PAYLOAD, "300-byte name");
    check(parse_raw_hello(name300, 255, &out) == 0 && strlen(out.name) == 255,
          "255-byte name is the longest accepted");
    check(parse_raw_hello((const uint8_t *)"a=b.txt", 7, &out) == 0,
          "'=' is fine (only the first one splits a .meta line)");
    check(parse_raw_hello((const uint8_t *)"..hidden", 8, &out) == 0,
          "a name that merely starts with '..' is fine");

    uft_hello empty = { .name = "" };
    check(uft_pack_hello(buf, sizeof buf, &empty) == -1, "sender side: empty name not packed");

    printf("== the wire format, written by hand\n");
    /* HELLO for a 12-byte file named a.txt, crc32 1b851995, block 1024.
     * The CRC (9c9e0a90) was computed with Python's zlib.crc32, an
     * implementation independent from this codebase. */
    static const uint8_t expected[] = {
        0x01, 0x00, 0x00, 0x15,                         /* HELLO, flags, payload_len 21 */
        0x00, 0x00, 0x00, 0x00,                         /* session_id 0 */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* seq 0 */
        0x9c, 0x9e, 0x0a, 0x90,                         /* CRC-32 */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, /* file_size 12 */
        0x1b, 0x85, 0x19, 0x95,                         /* file_crc32 */
        0x04, 0x00,                                     /* block_size 1024 */
        0x00, 0x05,                                     /* name length 5 */
        'a', '.', 't', 'x', 't',
    };
    uft_hello small = { .file_size = 12, .file_crc32 = 0x1b851995,
                        .block_size = 1024, .name = "a.txt" };
    n = uft_pack_hello(buf, sizeof buf, &small);
    check(n == (ssize_t)sizeof expected && memcmp(buf, expected, sizeof expected) == 0,
          "uft_pack_hello produces exactly the bytes above");

    printf("\n passed: %s\n", failures == 0 ? "all" : "NO");
    return failures != 0;
}
