/*
 * MD5 message digest (RFC 1321). Derived from the public-domain
 * implementation by Alexander Peslyak (Solar Designer).
 */
#include "md5.h"
#include <string.h>

#define F(x, y, z) ((z) ^ ((x) & ((y) ^ (z))))
#define G(x, y, z) ((y) ^ ((z) & ((x) ^ (y))))
#define H(x, y, z) ((x) ^ (y) ^ (z))
#define I(x, y, z) ((y) ^ ((x) | ~(z)))
#define ROL(x, n) ((((x) << (n)) | (((x) & 0xffffffffU) >> (32 - (n)))) & 0xffffffffU)
#define STEP(f, a, b, c, d, x, t, s) (a) += f((b), (c), (d)) + (x) + (t); (a) = ROL((a) & 0xffffffffU, (s)); (a) += (b); (a) &= 0xffffffffU;

static unsigned int rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static void md5_block(Md5 *m, const unsigned char *p)
{
    unsigned int a = m->a, b = m->b, c = m->c, d = m->d, x[16];
    int i;
    for (i = 0; i < 16; i++) x[i] = rd32(p + 4 * i);

    STEP(F, a, b, c, d, x[0], 0xd76aa478U, 7)  STEP(F, d, a, b, c, x[1], 0xe8c7b756U, 12)
    STEP(F, c, d, a, b, x[2], 0x242070dbU, 17) STEP(F, b, c, d, a, x[3], 0xc1bdceeeU, 22)
    STEP(F, a, b, c, d, x[4], 0xf57c0fafU, 7)  STEP(F, d, a, b, c, x[5], 0x4787c62aU, 12)
    STEP(F, c, d, a, b, x[6], 0xa8304613U, 17) STEP(F, b, c, d, a, x[7], 0xfd469501U, 22)
    STEP(F, a, b, c, d, x[8], 0x698098d8U, 7)  STEP(F, d, a, b, c, x[9], 0x8b44f7afU, 12)
    STEP(F, c, d, a, b, x[10], 0xffff5bb1U, 17) STEP(F, b, c, d, a, x[11], 0x895cd7beU, 22)
    STEP(F, a, b, c, d, x[12], 0x6b901122U, 7) STEP(F, d, a, b, c, x[13], 0xfd987193U, 12)
    STEP(F, c, d, a, b, x[14], 0xa679438eU, 17) STEP(F, b, c, d, a, x[15], 0x49b40821U, 22)

    STEP(G, a, b, c, d, x[1], 0xf61e2562U, 5)  STEP(G, d, a, b, c, x[6], 0xc040b340U, 9)
    STEP(G, c, d, a, b, x[11], 0x265e5a51U, 14) STEP(G, b, c, d, a, x[0], 0xe9b6c7aaU, 20)
    STEP(G, a, b, c, d, x[5], 0xd62f105dU, 5)  STEP(G, d, a, b, c, x[10], 0x02441453U, 9)
    STEP(G, c, d, a, b, x[15], 0xd8a1e681U, 14) STEP(G, b, c, d, a, x[4], 0xe7d3fbc8U, 20)
    STEP(G, a, b, c, d, x[9], 0x21e1cde6U, 5)  STEP(G, d, a, b, c, x[14], 0xc33707d6U, 9)
    STEP(G, c, d, a, b, x[3], 0xf4d50d87U, 14) STEP(G, b, c, d, a, x[8], 0x455a14edU, 20)
    STEP(G, a, b, c, d, x[13], 0xa9e3e905U, 5) STEP(G, d, a, b, c, x[2], 0xfcefa3f8U, 9)
    STEP(G, c, d, a, b, x[7], 0x676f02d9U, 14) STEP(G, b, c, d, a, x[12], 0x8d2a4c8aU, 20)

    STEP(H, a, b, c, d, x[5], 0xfffa3942U, 4)  STEP(H, d, a, b, c, x[8], 0x8771f681U, 11)
    STEP(H, c, d, a, b, x[11], 0x6d9d6122U, 16) STEP(H, b, c, d, a, x[14], 0xfde5380cU, 23)
    STEP(H, a, b, c, d, x[1], 0xa4beea44U, 4)  STEP(H, d, a, b, c, x[4], 0x4bdecfa9U, 11)
    STEP(H, c, d, a, b, x[7], 0xf6bb4b60U, 16) STEP(H, b, c, d, a, x[10], 0xbebfbc70U, 23)
    STEP(H, a, b, c, d, x[13], 0x289b7ec6U, 4) STEP(H, d, a, b, c, x[0], 0xeaa127faU, 11)
    STEP(H, c, d, a, b, x[3], 0xd4ef3085U, 16) STEP(H, b, c, d, a, x[6], 0x04881d05U, 23)
    STEP(H, a, b, c, d, x[9], 0xd9d4d039U, 4)  STEP(H, d, a, b, c, x[12], 0xe6db99e5U, 11)
    STEP(H, c, d, a, b, x[15], 0x1fa27cf8U, 16) STEP(H, b, c, d, a, x[2], 0xc4ac5665U, 23)

    STEP(I, a, b, c, d, x[0], 0xf4292244U, 6)  STEP(I, d, a, b, c, x[7], 0x432aff97U, 10)
    STEP(I, c, d, a, b, x[14], 0xab9423a7U, 15) STEP(I, b, c, d, a, x[5], 0xfc93a039U, 21)
    STEP(I, a, b, c, d, x[12], 0x655b59c3U, 6) STEP(I, d, a, b, c, x[3], 0x8f0ccc92U, 10)
    STEP(I, c, d, a, b, x[10], 0xffeff47dU, 15) STEP(I, b, c, d, a, x[1], 0x85845dd1U, 21)
    STEP(I, a, b, c, d, x[8], 0x6fa87e4fU, 6)  STEP(I, d, a, b, c, x[15], 0xfe2ce6e0U, 10)
    STEP(I, c, d, a, b, x[6], 0xa3014314U, 15) STEP(I, b, c, d, a, x[13], 0x4e0811a1U, 21)
    STEP(I, a, b, c, d, x[4], 0xf7537e82U, 6)  STEP(I, d, a, b, c, x[11], 0xbd3af235U, 10)
    STEP(I, c, d, a, b, x[2], 0x2ad7d2bbU, 15) STEP(I, b, c, d, a, x[9], 0xeb86d391U, 21)

    m->a = (m->a + a) & 0xffffffffU; m->b = (m->b + b) & 0xffffffffU;
    m->c = (m->c + c) & 0xffffffffU; m->d = (m->d + d) & 0xffffffffU;
}

void md5_init(Md5 *m)
{
    m->a = 0x67452301U; m->b = 0xefcdab89U; m->c = 0x98badcfeU; m->d = 0x10325476U;
    m->lo = 0; m->hi = 0;
}

void md5_update(Md5 *m, const unsigned char *data, unsigned int len)
{
    unsigned int used = m->lo & 63;
    unsigned int old = m->lo;
    m->lo = (m->lo + len) & 0xffffffffU;
    if (m->lo < old) m->hi++;
    if (used) {
        unsigned int space = 64 - used;
        if (len < space) { memcpy(m->buf + used, data, len); return; }
        memcpy(m->buf + used, data, space); md5_block(m, m->buf);
        data += space; len -= space;
    }
    while (len >= 64) { md5_block(m, data); data += 64; len -= 64; }
    memcpy(m->buf, data, len);
}

void md5_final(Md5 *m, unsigned char out[16])
{
    unsigned int used = m->lo & 63, bitsLo = (m->lo << 3) & 0xffffffffU, bitsHi = ((m->hi << 3) | (m->lo >> 29)) & 0xffffffffU;
    unsigned int v[4];
    int i;
    m->buf[used++] = 0x80;
    if (used > 56) { memset(m->buf + used, 0, 64 - used); md5_block(m, m->buf); used = 0; }
    memset(m->buf + used, 0, 56 - used);
    for (i = 0; i < 4; i++) { m->buf[56 + i] = (unsigned char)(bitsLo >> (8 * i)); m->buf[60 + i] = (unsigned char)(bitsHi >> (8 * i)); }
    md5_block(m, m->buf);
    v[0] = m->a; v[1] = m->b; v[2] = m->c; v[3] = m->d;
    for (i = 0; i < 16; i++) out[i] = (unsigned char)(v[i / 4] >> (8 * (i % 4)));
}

void md5_hex(const unsigned char *data, unsigned int len, char hex[33])
{
    static const char digits[] = "0123456789abcdef";
    Md5 m; unsigned char out[16]; int i;
    md5_init(&m); md5_update(&m, data, len); md5_final(&m, out);
    for (i = 0; i < 16; i++) { hex[2 * i] = digits[out[i] >> 4]; hex[2 * i + 1] = digits[out[i] & 15]; }
    hex[32] = 0;
}
