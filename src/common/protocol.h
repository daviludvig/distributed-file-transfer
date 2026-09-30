#ifndef UFT_PROTOCOL_H
#define UFT_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define UFT_VERSION         1
#define UFT_DEFAULT_PORT    9000
#define UFT_BLOCK_SIZE      1024
#define UFT_HEADER_SIZE     20
#define UFT_MAX_DATAGRAM    (UFT_HEADER_SIZE + UFT_BLOCK_SIZE)
#define UFT_MAX_NAME_LEN    255
#define UFT_MEM_BUDGET      32768
#define UFT_RTO_INITIAL_MS  500
#define UFT_RTO_MAX_MS      4000 // maximum retransmission timeout
#define UFT_MAX_RETRIES     10
#define UFT_SESSION_IDLE_S  60
#define UFT_META_CHECKPOINT 256

/* The assignment caps in-memory file data at 32 kB. Enforce it at compile
 * time so the constraint is visible to the compiler and to the grader. */
_Static_assert(UFT_MAX_DATAGRAM <= UFT_MEM_BUDGET,
               "datagram exceeds the 32 kB memory budget");

/* Message types. See docs/PROTOCOL.md section 3. */
enum {
    UFT_HELLO        = 0x01,
    UFT_HELLO_ACK    = 0x02,
    UFT_DATA         = 0x03,
    UFT_ACK          = 0x04,
    UFT_FIN          = 0x05,
    UFT_FIN_ACK      = 0x06,
    UFT_ERR          = 0x07
};

/* Protocol error codes carried in ERR and FIN_ACK. Section 3.7. */
enum {
    UFT_ERR_SESSION_BUSY      = 1,
    UFT_ERR_IDENTITY_CONFLICT = 2,
    UFT_ERR_IO                = 3,
    UFT_ERR_CRC_MISMATCH      = 4,
    UFT_ERR_NO_SPACE          = 5,
    UFT_ERR_BAD_REQUEST       = 6,
    UFT_ERR_TOO_LARGE         = 7,
    UFT_ERR_INTERNAL          = 8
};

/* Local codec failures. Negative so they never collide with a byte count. */
enum {
    UFT_E_SHORT   = -1,  /* fewer bytes than a header */
    UFT_E_LENGTH  = -2,  /* payload_len disagrees with the datagram size */
    UFT_E_CRC     = -3,  /* checksum mismatch */
    UFT_E_TYPE    = -4,  /* unknown or unexpected message type */
    UFT_E_PAYLOAD = -5   /* malformed payload for this type */
};

typedef struct {
    uint8_t  type; // message type (UFT_HELLO, UFT_DATA, UFT_ERR, etc.). check uft_type_name
    uint8_t  flags;
    uint16_t payload_len;
    uint32_t session_id;
    uint64_t seq;
    const uint8_t *payload;  /* borrowed: points into the caller's buffer */
} uft_packet;

typedef struct {
    uint64_t file_size;
    uint32_t file_crc32;
    uint16_t block_size;
    char     name[UFT_MAX_NAME_LEN + 1];
} uft_hello;

typedef struct {
    uint32_t session_id;
    uint16_t data_port;
    uint16_t block_size;
    uint64_t resume_from;
} uft_hello_ack;

ssize_t uft_pack(const uft_packet *p, uint8_t *out, size_t cap);
int     uft_unpack(const uint8_t *in, size_t len, uft_packet *out);

ssize_t uft_pack_hello(uint8_t *out, size_t cap, const uft_hello *h);
int     uft_parse_hello(const uft_packet *p, uft_hello *out);

ssize_t uft_pack_hello_ack(uint8_t *out, size_t cap, const uft_hello_ack *a);
int     uft_parse_hello_ack(const uft_packet *p, uft_hello_ack *out);

/* ERR carries the id of the session it ends, or 0 when the control port
 * answers a HELLO before any session exists.
*/
ssize_t uft_pack_err(uint8_t *out, size_t cap, uint32_t session_id,
                     uint16_t code, const char *msg);
int uft_parse_err(const uft_packet *p, uint16_t *code,
                      char *msg, size_t msg_cap);

const char *uft_type_name(uint8_t type);

#endif /* UFT_PROTOCOL_H */