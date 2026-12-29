#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <threads.h>

// The pinned mlibc allocates a thread control block before checking whether
// the OS supports creating a thread. Sodium has one thread per process.
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*entry)(void *), void *arg) {
    (void)thread;
    (void)attr;
    (void)entry;
    (void)arg;
    return ENOSYS;
}

int __wrap_thrd_create(thrd_t *thread, thrd_start_t entry, void *arg) {
    (void)thread;
    (void)entry;
    (void)arg;
    return thrd_error;
}

// Frigg adds header and alignment padding before requesting pages. Reject
// sizes outside Sodium's 32-bit address space before that arithmetic can wrap.
// Keep allocation, copying and ownership in mlibc.
void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void *__real_aligned_alloc(size_t, size_t);
int __real_posix_memalign(void **, size_t, size_t);

static void *allocation_result(void *ptr, size_t size) {
    if (!ptr && size)
        errno = ENOMEM;
    return ptr;
}

void *__wrap_malloc(size_t size) {
    return allocation_result(size <= UINT32_MAX ? __real_malloc(size) : NULL, size);
}

void *__wrap_calloc(size_t count, size_t size) {
    if (size && count > UINT32_MAX / size) {
        errno = ENOMEM;
        return NULL;
    }
    return allocation_result(__real_calloc(count, size), count * size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    return allocation_result(size <= UINT32_MAX ? __real_realloc(ptr, size) : NULL, size);
}

void *__wrap_aligned_alloc(size_t alignment, size_t size) {
    if (!alignment || (alignment & (alignment - 1)) || size % alignment) {
        errno = EINVAL;
        return NULL;
    }
    if (alignment > UINT32_MAX || size > UINT32_MAX) {
        errno = ENOMEM;
        return NULL;
    }
    return __real_aligned_alloc(alignment, size);
}

int __wrap_posix_memalign(void **ptr, size_t alignment, size_t size) {
    if (alignment < sizeof(void *) || (alignment & (alignment - 1)))
        return EINVAL;
    if (alignment > UINT32_MAX || size > UINT32_MAX)
        return ENOMEM;
    return __real_posix_memalign(ptr, alignment, size);
}
