#ifndef MD5_H
#define MD5_H
/* Minimal MD5 (RFC 1321). */
typedef struct { unsigned int a, b, c, d, lo, hi; unsigned char buf[64]; } Md5;
void md5_init(Md5 *m);
void md5_update(Md5 *m, const unsigned char *data, unsigned int len);
void md5_final(Md5 *m, unsigned char out[16]);
void md5_hex(const unsigned char *data, unsigned int len, char hex[33]);
#endif
