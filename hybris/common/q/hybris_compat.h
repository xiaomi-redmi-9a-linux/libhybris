#ifndef HYBRIS_ANDROID_MM_COMPAT_H_
#define HYBRIS_ANDROID_MM_COMPAT_H_

#ifndef __ASSEMBLER__

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _LARGEFILE64_SOURCE
#define _LARGEFILE64_SOURCE
#endif

#include <string.h>
#include <memory.h>
#include <unistd.h>
#include <errno.h>
#include <sys/types.h>
#include <pthread.h>

#ifndef __BEGIN_DECLS
#if defined(__cplusplus)
#define __BEGIN_DECLS extern "C" {
#define __END_DECLS }
#else
#define __BEGIN_DECLS
#define __END_DECLS
#endif
#endif

#ifndef TEMP_FAILURE_RETRY
#define TEMP_FAILURE_RETRY(exp) ({         \
    __typeof__(exp) _rc;                   \
    do {                                   \
        _rc = (exp);                       \
    } while (_rc == -1 && errno == EINTR); \
    _rc; })
#endif

#ifndef off64_t
typedef off_t off64_t;
#endif

typedef void (*__sighandler_t)(int);
#ifndef PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP { { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0 } }
#endif

#ifndef R_AARCH64_IRELATIVE
#define R_AARCH64_IRELATIVE 1032
#endif

#ifndef R_AARCH64_TLSDESC
#define R_AARCH64_TLSDESC 1031
#endif

#ifdef __cplusplus
static inline const char *gnu_basename(const char *path) {
    const char *last = strrchr(path, '/');
    return last ? last + 1 : path;
}
#define basename gnu_basename

extern "C" size_t strlcpy(char *dest, const char *src, size_t size);
extern "C" size_t strlcat(char *dst, const char *src, size_t size);
#else
size_t strlcpy(char *dest, const char *src, size_t size);
size_t strlcat(char *dst, const char *src, size_t size);
#endif

#define ELF_ST_BIND(x)          ((x) >> 4)

#ifndef PAGE_SIZE
#define PAGE_SIZE 4096
#endif

#define PAGE_MASK (~(PAGE_SIZE - 1))

/*
 * From bionic/libc/include/elf.h
 *
 * Experimental support for SHT_RELR sections. For details, see proposal
 * at https://groups.google.com/forum/#!topic/generic-abi/bX460iggiKg
 */
#ifndef DT_ANDROID_RELR
#define DT_ANDROID_RELR 0x6fffe000
#endif
#ifndef DT_ANDROID_RELRSZ
#define DT_ANDROID_RELRSZ 0x6fffe001
#endif
#ifndef DT_ANDROID_RELRENT
#define DT_ANDROID_RELRENT 0x6fffe003
#endif
#ifndef DT_ANDROID_RELRCOUNT
#define DT_ANDROID_RELRCOUNT 0x6fffe005
#endif

/* Defined in glibc >= 2.36, and used in bionic since apilevel 30 */
#ifndef DT_RELRSZ
#define DT_RELRSZ 35
#endif

#ifndef DT_RELR
#define DT_RELR 36
#endif

#ifndef DT_RELRENT
#define DT_RELRENT 37
#endif

/*
 * From bionic/libc/include/elf.h
 *
 * Android compressed rel/rela sections
 */
#ifndef DT_ANDROID_REL
#define DT_ANDROID_REL (DT_LOOS + 2)
#endif
#ifndef DT_ANDROID_RELSZ
#define DT_ANDROID_RELSZ (DT_LOOS + 3)
#endif

#ifndef DT_ANDROID_RELA
#define DT_ANDROID_RELA (DT_LOOS + 4)
#endif
#ifndef DT_ANDROID_RELASZ
#define DT_ANDROID_RELASZ (DT_LOOS + 5)
#endif

/*
 * From bionic/libc/include/bits/elf_arm64.h
 */
#ifndef R_AARCH64_TLS_DTPREL64
#define R_AARCH64_TLS_DTPREL64          1028    /* Module-relative offset. */
#endif
#ifndef R_AARCH64_TLS_DTPMOD64
#define R_AARCH64_TLS_DTPMOD64          1029    /* Module index. */
#endif
#ifndef R_AARCH64_TLS_TPREL64
#define R_AARCH64_TLS_TPREL64           1030    /* TP-relative offset. */
#endif

/*
 * From bionic/libc/include/bits/elf_arm64.h
 *
 * Dynamic array tags
 */
#ifndef DT_AARCH64_BTI_PLT
#define DT_AARCH64_BTI_PLT              0x70000001
#endif
#ifndef DT_AARCH64_PAC_PLT
#define DT_AARCH64_PAC_PLT              0x70000003
#endif
#ifndef DT_AARCH64_VARIANT_PCS
#define DT_AARCH64_VARIANT_PCS          0x70000005
#endif

#endif /* !__ASSEMBLER__ */

#endif /* HYBRIS_ANDROID_MM_COMPAT_H_ */
