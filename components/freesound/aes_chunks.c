// The ESP32's hardware AES driver (ESP-IDF, mbedtls/port/aes/block/esp_aes.c) holds a
// critical section, interrupts off on its core, for a whole call. TLS decrypts a record in
// one call: 16 KB, 3.4 ms, longer than the Macro Osc's renders are ahead, so a freesound
// download left blocks silent (2026-12-20). The linker sends the calls here (--wrap in
// CMakeLists.txt) and they go on in pieces; the mode's state (counter, stream block, offset)
// is the caller's, so the result is the same. Software AES was interruptible too, but made
// the download more than twice as long.
#include "sdkconfig.h"
#include "aes/esp_aes.h"

#define AES_PIECE 512       // about 0.1 ms

int __real_esp_aes_crypt_ctr(esp_aes_context *ctx, size_t length, size_t *nc_off,
                             unsigned char nonce_counter[16], unsigned char stream_block[16],
                             const unsigned char *input, unsigned char *output);

int __wrap_esp_aes_crypt_ctr(esp_aes_context *ctx, size_t length, size_t *nc_off,
                             unsigned char nonce_counter[16], unsigned char stream_block[16],
                             const unsigned char *input, unsigned char *output)
{
    int ret;
    do {
        const size_t n = length < AES_PIECE ? length : AES_PIECE;
        ret = __real_esp_aes_crypt_ctr(ctx, n, nc_off, nonce_counter, stream_block, input, output);
        input += n;
        output += n;
        length -= n;
    } while (ret == 0 && length > 0);
    return ret;
}
