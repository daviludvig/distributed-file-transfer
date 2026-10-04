#include "common/protocol.h"
#include "common/crc32.h"

#include <string.h>

/* Every integer goes to the wire byte by byte. Never memcpy a struct:
 * padding and endianness are not portable. */
static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static void put_u64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (56 - 8 * i));
}

static uint16_t get_u16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

static uint32_t get_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static uint64_t get_u64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
    return v;
}

/* This function serializes a uft_packet structure into a byte buffer, 
 * preparing the packet for transmission over the network. 
 * It returns the total number of bytes written to the buffer, or -1 if 
 * the payload length exceeds UFT_BLOCK_SIZE or if the provided buffer 
 * capacity is insufficient. The CRC32 checksum is computed over the 
 * entire packet, with the CRC field zeroed during computation. 4
 * 
 * @param p Pointer to the uft_packet structure to be packed.
 * @param out Pointer to the output buffer where the packed data will be stored.
 * @param cap The capacity of the output buffer in bytes.
 * 
 * @return The total number of bytes written to the output buffer, or -1 on error
*/
ssize_t uft_pack(const uft_packet *p, uint8_t *out, size_t cap)
{
    if (p->payload_len > UFT_BLOCK_SIZE) return -1;

    size_t total = UFT_HEADER_SIZE + p->payload_len;
    if (cap < total) return -1;

    out[0] = p->type;
    out[1] = p->flags;
    put_u16(out + 2,  p->payload_len);
    put_u32(out + 4,  p->session_id);
    put_u64(out + 8,  p->seq);
    put_u32(out + 16, 0);  /* CRC field zeroed while it is computed */

    if (p->payload_len > 0)
        memcpy(out + UFT_HEADER_SIZE, p->payload, p->payload_len);

    put_u32(out + 16, crc32_buffer(out, total));
    return (ssize_t)total;
}

/* This function deserializes a byte buffer into a uft_packet structure, 
 * validating the packet's integrity and correctness. It checks for 
 * sufficient length, validates the payload length, computes and verifies 
 * the CRC32 checksum, and ensures the message type is recognized. 
 * 
 * @param in Pointer to the input buffer containing the packed data.
 * @param len The length of the input buffer in bytes.
 * @param out Pointer to the uft_packet structure where the unpacked data will be stored.
 * 
 * @return 0 on success, or a negative error code indicating the type of failure:
 *         UFT_E_SHORT   - fewer bytes than a header
 *         UFT_E_LENGTH  - payload_len disagrees with the datagram size
 *         UFT_E_CRC     - checksum mismatch
 *         UFT_E_TYPE    - unknown or unexpected message type
 *         UFT_E_PAYLOAD - malformed payload for this type
*/
int uft_unpack(const uint8_t *in, size_t len, uft_packet *out)
{
    /* Validation order matters: never let a malformed datagram advance
     * session state. */
    if (len < UFT_HEADER_SIZE) return UFT_E_SHORT;

    uint16_t plen = get_u16(in + 2);
    if (plen > UFT_BLOCK_SIZE)                     return UFT_E_LENGTH;
    if ((size_t)plen + UFT_HEADER_SIZE != len)     return UFT_E_LENGTH;

    /* Recompute streaming, with four zero bytes standing in for the CRC
     * field, so the datagram never has to be copied. */
    static const uint8_t zeros[4] = { 0, 0, 0, 0 };
    uint32_t crc = crc32_init();
    crc = crc32_update(crc, in, 16);
    crc = crc32_update(crc, zeros, 4);
    crc = crc32_update(crc, in + UFT_HEADER_SIZE, plen);
    if (crc32_final(crc) != get_u32(in + 16)) return UFT_E_CRC;

    uint8_t type = in[0];
    if (type < UFT_HELLO || type > UFT_ERR) return UFT_E_TYPE;

    out->type        = type;
    out->flags       = in[1];
    out->payload_len = plen;
    out->session_id  = get_u32(in + 4);
    out->seq         = get_u64(in + 8);
    out->payload     = (plen > 0) ? in + UFT_HEADER_SIZE : NULL;
    return 0;
}

/* This function serializes a uft_hello structure into a byte buffer, preparing the 
 * HELLO packet for transmission over the network. It returns the total number of 
 * bytes written to the buffer, or -1 if the name length is invalid or if the 
 * provided buffer capacity is insufficient. 

 * @param out Pointer to the output buffer where the packed data will be stored.
 * @param cap The capacity of the output buffer in bytes.
 * @param h Pointer to the uft_hello structure to be packed.
 * @return The total number of bytes written to the output buffer, or -1 on error.
*/
ssize_t uft_pack_hello(uint8_t *out, size_t cap, const uft_hello *h)
{
    size_t nlen = strlen(h->name);
    if (nlen == 0 || nlen > UFT_MAX_NAME_LEN) return -1;

    uint8_t payload[16 + UFT_MAX_NAME_LEN];
    put_u64(payload + 0,  h->file_size);
    put_u32(payload + 8,  h->file_crc32);
    put_u16(payload + 12, h->block_size);
    put_u16(payload + 14, (uint16_t)nlen);
    memcpy(payload + 16, h->name, nlen);

    uft_packet p = {
        .type = UFT_HELLO, .flags = 0,
        .payload_len = (uint16_t)(16 + nlen),
        .session_id = 0, .seq = 0, .payload = payload
    };
    return uft_pack(&p, out, cap);
}

int uft_parse_hello(const uft_packet *p, uft_hello *out)
{
    if (p->type != UFT_HELLO)  return UFT_E_TYPE;
    if (p->payload_len < 16)   return UFT_E_PAYLOAD;

    const uint8_t *b = p->payload;
    uint16_t nlen = get_u16(b + 14);
    if (nlen == 0 || nlen > UFT_MAX_NAME_LEN)    return UFT_E_PAYLOAD;
    if ((size_t)16 + nlen != p->payload_len)     return UFT_E_PAYLOAD;

    /* A receiver that trusts a client-supplied path writes wherever the
     * client says. This loop is the only thing preventing that. */
    for (uint16_t i = 0; i < nlen; i++) {
        uint8_t c = b[16 + i];
        /* '/' would escape the directory. Control bytes, '\n' above all,
         * would forge lines in the key=value .meta sidecar. '\0' is one. */
        if (c == '/' || c < 0x20 || c == 0x7f) return UFT_E_PAYLOAD;
    }

    memcpy(out->name, b + 16, nlen);
    out->name[nlen] = '\0';
    if (strcmp(out->name, ".") == 0 || strcmp(out->name, "..") == 0)
        return UFT_E_PAYLOAD;

    out->file_size  = get_u64(b + 0);
    out->file_crc32 = get_u32(b + 8);
    out->block_size = get_u16(b + 12);
    return 0;
}

ssize_t uft_pack_hello_ack(uint8_t *out, size_t cap, const uft_hello_ack *a)
{
    uint8_t payload[16];
    put_u32(payload + 0, a->session_id);
    put_u16(payload + 4, a->data_port);
    put_u16(payload + 6, a->block_size);
    put_u64(payload + 8, a->resume_from);

    uft_packet p = {
        .type = UFT_HELLO_ACK, .flags = 0, .payload_len = 16,
        .session_id = a->session_id, .seq = 0, .payload = payload
    };
    return uft_pack(&p, out, cap);
}

int uft_parse_hello_ack(const uft_packet *p, uft_hello_ack *out)
{
    if (p->type != UFT_HELLO_ACK) return UFT_E_TYPE;
    if (p->payload_len != 16)     return UFT_E_PAYLOAD;

    out->session_id  = get_u32(p->payload + 0);
    out->data_port   = get_u16(p->payload + 4);
    out->block_size  = get_u16(p->payload + 6);
    out->resume_from = get_u64(p->payload + 8);
    return 0;
}

/*
* This func packs an ERR message.
*/
ssize_t uft_pack_err(uint8_t *out, size_t cap, uint32_t session_id,
                     uint16_t code, const char *msg)
{
    /* The message is for logs only: cut it rather than fail to report. */
    size_t mlen = strlen(msg);

    if (mlen > UFT_BLOCK_SIZE - 4) mlen = UFT_BLOCK_SIZE - 4;

    uint8_t payload[UFT_BLOCK_SIZE];
    put_u16(payload + 0, code);
    put_u16(payload + 2, (uint16_t)mlen);
    memcpy(payload + 4, msg, mlen);

    uft_packet p = {
        .type = UFT_ERR, .flags = 0,
        .payload_len = (uint16_t)(4 + mlen),
        .session_id = session_id, .seq = 0, .payload = payload
    };
    return uft_pack(&p, out, cap);
}

/**
 * This func parses an ERR message. 
 * @param p Pointer to the uft_packet structure containing the ERR message.
 * @param code Pointer to a uint16_t variable where the error code will be stored.
 * @param msg Pointer to a character buffer where the error message will be stored.
 * @param msg_cap The capacity of the msg buffer in bytes.
 * @return 0 on success, or a negative error code indicating the type of failure:
 *         UFT_E_TYPE    - the packet is not of type UFT_ERR
 *         UFT_E_PAYLOAD - the payload is malformed or too short
 */
int    uft_parse_err(const uft_packet *p, uint16_t *code,
                      char *msg, size_t msg_cap) 
{

    if (p->type != UFT_ERR) return UFT_E_TYPE;
    if (p->payload_len < 4) return UFT_E_PAYLOAD;

    uint16_t mlen = get_u16(p->payload + 2);
    if ((size_t)4 + mlen != p->payload_len) return UFT_E_PAYLOAD;

    *code = get_u16(p->payload + 0);
    if (msg_cap > 0) {
        size_t n = (mlen < msg_cap - 1) ? mlen : msg_cap - 1;
        memcpy(msg, p->payload + 4, n);
        msg[n] = '\0';
    }
    return 0;
}

const char *uft_type_name(uint8_t type)
{
    switch (type) {
        case UFT_HELLO:     return "HELLO";
        case UFT_HELLO_ACK: return "HELLO_ACK";
        case UFT_DATA:      return "DATA";
        case UFT_ACK:       return "ACK";
        case UFT_FIN:       return "FIN";
        case UFT_FIN_ACK:   return "FIN_ACK";
        case UFT_ERR:       return "ERR";
        default:            return "UNKNOWN";
    }
}
