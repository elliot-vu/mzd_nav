#ifndef AES128_H
#define AES128_H
#include <stdint.h>
#include <stddef.h>
/* AES-128-CBC. len MUST be a multiple of 16. in and out may alias. */
void aes128_cbc_encrypt(const uint8_t key[16], const uint8_t iv[16],
                        const uint8_t *in, uint8_t *out, size_t len);
void aes128_cbc_decrypt(const uint8_t key[16], const uint8_t iv[16],
                        const uint8_t *in, uint8_t *out, size_t len);
#endif
