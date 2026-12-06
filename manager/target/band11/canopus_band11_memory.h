/* Heap and executable-memory helpers for target-provided firmware bindings */
#ifndef CANOPUS_BAND11_MEMORY_H
#define CANOPUS_BAND11_MEMORY_H
#include <stdint.h>
#include "canopus_band11_addresses.h"
#include <stddef.h>
#ifndef B11_HEAP_START_OFFSET
#define B11_HEAP_START_OFFSET 0x1cu
#define B11_HEAP_END_OFFSET 0x20u
#endif
#ifndef B11_MALLINFO_WORDS
#define B11_MALLINFO_WORDS 7
#endif
#ifndef B11_UMEM_LIMIT
#define B11_UMEM_LIMIT 0x3D000000u
#endif
#define B11_REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define B11_MPU_CTRL 0xE000ED94u
#define B11_MPU_RNR 0xE000ED98u
#define B11_MPU_RBAR 0xE000ED9Cu
#define B11_MPU_RLAR 0xE000EDA0u
static inline void b11_barrier(void) { __asm__ volatile("dsb sy\nisb sy" ::: "memory"); }
static inline uint32_t b11_irq_lock(void) {
    uint32_t p; __asm__ volatile("mrs %0, primask\ncpsid i" : "=r"(p) :: "memory"); return p;
}
static inline void b11_irq_unlock(uint32_t p) { __asm__ volatile("msr primask, %0" :: "r"(p) : "memory"); }
static inline int b11_context_ok(void) {
    uint32_t control, ipsr;
    __asm__ volatile("mrs %0, control\nmrs %1, ipsr" : "=r"(control), "=r"(ipsr));
    return !(control & 1u) && !ipsr && B11_REG(B11_MPU_CTRL) == 5u &&
           ((B11_REG(0xE000ED90u) >> 8) & 0xffu) == 8u &&
           B11_REG(0xE000EDC0u) == 0x00447722u;
}
static inline int b11_heap_contains(uintptr_t p, uint32_t size) {
    uintptr_t heap = B11_REG(B11_KMEM_SLOT);
    if (heap < 0x20000000u || heap > 0x20160000u - 0x24u) return 0;
    return p > B11_REG(heap + B11_HEAP_START_OFFSET) && p < 0x20160000u &&
           size <= 0x20160000u - p && p + size <= B11_REG(heap + B11_HEAP_END_OFFSET);
}
/* Heap exhaustion can panic, so gate allocation on the largest free block
 * mallinfo uses an AAPCS hidden return pointer followed by the heap argument */
struct b11_mallinfo {
    uint32_t arena, ordblks, aordblks, mxordblk, uordblks, fordblks;
#if B11_MALLINFO_WORDS == 7
    uint32_t usmblks;
#endif
};
/* Match the allocator rounding and memalign overhead before checking capacity */
static inline uint32_t b11_alloc_request(uint32_t alignment, uint32_t size) {
    uint32_t want = size < 12u ? 12u : size;
    if (alignment == 0u || (alignment & (alignment - 1u)) != 0u ||
        alignment >= 0x7FFFFFFFu) return 0xFFFFFFFFu;
    if (alignment > 8u) {
        uint32_t slack = alignment < 16u ? 16u : alignment;
        if (want > 0xFFFFFFFFu - 7u) return 0xFFFFFFFFu;
        want = (want + 7u) & ~7u;
        if (slack > 0x3FFFFFFFu || want > 0xFFFFFFFFu - 2u * slack) return 0xFFFFFFFFu;
        want += 2u * slack;
    }
    if (want > 0xFFFFFFFFu - 11u) return 0xFFFFFFFFu;
    return (want + 11u) & ~7u;
}
/* Leave a chunk of headroom: another task may allocate between the query and
 * the request, and a false negative only fails one module load. */
#define B11_ALLOC_MARGIN 256u
static inline int b11_heap_can_alloc(uintptr_t heap, uint32_t alignment,
                                     uint32_t size) {
    typedef void *(*fn)(struct b11_mallinfo *, void *);
    struct b11_mallinfo info;
    uint32_t need = b11_alloc_request(alignment, size);
    if (heap == 0u || need == 0xFFFFFFFFu ||
        need > 0xFFFFFFFFu - B11_ALLOC_MARGIN) return 0;
    info.mxordblk = 0u;
    ((fn)(uintptr_t)B11_MM_MALLINFO)(&info, (void *)heap);
    return info.mxordblk >= need + B11_ALLOC_MARGIN;
}
static inline void *b11_alloc(uint32_t alignment, uint32_t size) {
    typedef void *(*fn)(void *, uint32_t, uint32_t);
    uintptr_t heap = B11_REG(B11_KMEM_SLOT);
    void *p;
    if (!b11_heap_can_alloc(heap, alignment, size)) return 0;
    p = ((fn)(uintptr_t)B11_MM_MEMALIGN)((void *)heap, alignment, size);
    return p;
}
static inline void b11_free(void *p) {
    if (p) ((void (*)(void *))(uintptr_t)B11_KMEM_FREE)(p);
}
/* Input ELF and relocation bookkeeping use Umem to preserve the kernel heap */
static inline void *b11_temp_alloc(uint32_t alignment, uint32_t size) {
    typedef void *(*fn)(void *, uint32_t, uint32_t);
    uintptr_t heap = B11_REG(B11_UMEM_SLOT), p;
    if (heap != B11_UMEM_DESCRIPTOR) return 0;
    if (!b11_heap_can_alloc(heap, alignment, size)) return 0;
    p = (uintptr_t)((fn)(uintptr_t)B11_MM_MEMALIGN)((void *)heap, alignment, size);
    if (!p) return 0;
    if (p <= B11_REG(heap + B11_HEAP_START_OFFSET) || p >= B11_UMEM_LIMIT ||
        size > B11_UMEM_LIMIT - p || p + size > B11_REG(heap + B11_HEAP_END_OFFSET)) return 0;
    return (void *)p;
}
static inline void b11_temp_free(void *p) {
    if (p) ((void (*)(void *))(uintptr_t)B11_UMEM_FREE)(p);
}
/* Umem executes through its code alias without occupying a kernel MPU region */
#define B11_PSRAM_EXEC_DELTA 0x20000000u
/* Returns the instruction view of a Umem range, or 0 when the range is not
 * Umem or an enabled MPU region overrides the default map there. */
static inline uint32_t b11_exec_alias(uintptr_t data, uint32_t size) {
    uint32_t irq, old, id, base, end, rbar, rlar;
    uint32_t result;
    if (data < 0x3C000000u || data >= B11_UMEM_LIMIT || !size ||
        size > B11_UMEM_LIMIT - data) return 0;
    base = (uint32_t)(data - B11_PSRAM_EXEC_DELTA);
    end = base + size - 1u;
    result = base;
    irq = b11_irq_lock(); old = B11_REG(B11_MPU_RNR);
    for (id = 0u; id < 8u; id++) {
        B11_REG(B11_MPU_RNR) = id;
        rbar = B11_REG(B11_MPU_RBAR); rlar = B11_REG(B11_MPU_RLAR);
        if ((rlar & 1u) && base <= (rlar | 31u) && end >= (rbar & ~31u)) {
            result = 0u;
            break;
        }
    }
    B11_REG(B11_MPU_RNR) = old; b11_barrier(); b11_irq_unlock(irq);
    return result;
}
/* Publish data writes to the instruction view with both caches already enabled */
static inline int b11_publish_code(void) {
    typedef void (*leaf_fn)(void);
    if (!(B11_REG(0x07FFA000u) & 1u) || !(B11_REG(0x07FFC000u) & 1u)) return -1;
    ((leaf_fn)(uintptr_t)B11_CACHE_D_CLEAN)();
    ((leaf_fn)(uintptr_t)B11_CACHE_BARRIER)();
    ((leaf_fn)(uintptr_t)B11_CACHE_I_INVALIDATE)();
    ((leaf_fn)(uintptr_t)B11_CACHE_BARRIER)();
    return 0;
}
/* Reserve regions 4..6 and leave region 7 to the firmware
 * Update the bitmap and hardware under the interrupt lock */
static inline int b11_map_exec(uint32_t base, uint32_t size) {
    uint32_t irq, old, id, end, rbar, rlar;
    int result = -1;
    if (!b11_context_ok() || (base & 31u) || !size || (size & 31u) ||
        !b11_heap_contains(base, size)) return -1;
    end = base + size - 1u;
    irq = b11_irq_lock(); old = B11_REG(B11_MPU_RNR);
    /* PMSAv8 overlapping enabled regions fault even when both allow access.
     * Check hardware too: the allocator bitmap alone is insufficient. */
    for (id = 0u; id < 8u; id++) {
        B11_REG(B11_MPU_RNR) = id;
        rbar = B11_REG(B11_MPU_RBAR); rlar = B11_REG(B11_MPU_RLAR);
        if ((rlar & 1u) && base <= (rlar | 31u) && end >= (rbar & ~31u)) goto done;
    }
    __asm__ volatile("dmb sy" ::: "memory");
    for (id = 4u; id < 7u; id++) {
        if (B11_REG(B11_MPU_BITMAP) & (1u << id)) continue;
        B11_REG(B11_MPU_RNR) = id;
        if (B11_REG(B11_MPU_RLAR) & 1u) continue;
        B11_REG(B11_MPU_BITMAP) |= 1u << id;
        B11_REG(B11_MPU_RBAR) = base | 6u; /* RO, executable */
        B11_REG(B11_MPU_RLAR) = (end & ~31u) | 3u; /* MAIR1 */
        b11_barrier();
        if (B11_REG(B11_MPU_RBAR) == (base | 6u) &&
            B11_REG(B11_MPU_RLAR) == ((end & ~31u) | 3u)) result = (int)id;
        else {
            B11_REG(B11_MPU_RLAR) = 0u;
            b11_barrier(); B11_REG(B11_MPU_BITMAP) &= ~(1u << id);
        }
        break;
    }
done:
    B11_REG(B11_MPU_RNR) = old; b11_barrier(); b11_irq_unlock(irq);
    return result;
}
static inline void b11_unmap(uint32_t id) {
    uint32_t irq, old;
    if (id < 4u || id >= 7u) return;
    irq = b11_irq_lock(); old = B11_REG(B11_MPU_RNR);
    B11_REG(B11_MPU_RNR) = id; B11_REG(B11_MPU_RLAR) = 0u;
    b11_barrier(); B11_REG(B11_MPU_BITMAP) &= ~(1u << id);
    B11_REG(B11_MPU_RNR) = old; b11_irq_unlock(irq);
}
static inline uint32_t b11_crc32(const void *data, uint32_t size) {
    const uint8_t *p = data; uint32_t crc = ~0u, bit;
    while (size--) { crc ^= *p++; for (bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u))); }
    return ~crc;
}
static inline int b11_read_file(const char *path, void *data, uint32_t size, uint32_t crc) {
    typedef int32_t (*read_fn)(int, void *, uint32_t);
    int fd = ((int (*)(const char *, int, ...))(uintptr_t)FW_NUTTX_OPEN)(path, 1);
    uint32_t done = 0; uint8_t extra; int32_t got;
    if (fd < 0) return -1;
    while (done < size) {
        got = ((read_fn)(uintptr_t)FW_NUTTX_READ)(fd, (uint8_t *)data + done, size - done);
        if (got <= 0 || (uint32_t)got > size - done) break;
        done += (uint32_t)got;
    }
    got = ((read_fn)(uintptr_t)FW_NUTTX_READ)(fd, &extra, 1);
    ((int (*)(int))(uintptr_t)FW_NUTTX_CLOSE)(fd);
    return done == size && got == 0 && b11_crc32(data, size) == crc ? 0 : -1;
}
#endif
