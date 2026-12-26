#ifndef _H_CORE_HASH_
#define _H_CORE_HASH_
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file hash.h
 * @brief General-purpose string hash functions.
 */

/**
 * @brief SDBM hash (Sedgewick/Berkeley) of a NUL-terminated string.
 *
 * Classic recurrence `h = c + (h << 6) + (h << 16) - h`; fast, well
 * distributed for short identifier-like keys, and 32-bit. **Not**
 * cryptographic — never use for security purposes.
 */
uint32_t hash_sdb(const char *str);

#ifdef __cplusplus
}
#endif
#endif
