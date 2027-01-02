#ifndef SHA256_H
#define SHA256_H
#include <stddef.h>

/* SHA-256 of a file, as 64 lowercase hex characters. Returns 0 on success, -1 if the file cannot be read,
   -2 if *cancel turned non-zero. prog gets the bytes done so far. */
int sha256_file(const char *path, char hex[65], volatile int *cancel, void (*prog)(long long done, long long total));
/* Same for a block of memory (used by the self test). */
void sha256_mem(const unsigned char *data, size_t len, char hex[65]);
#endif
