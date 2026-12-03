#include "faults.h"
#include <errno.h>
#include <stdarg.h>
#include <string.h>

typedef struct { size_t call; int error, always; } Failure;
static Failure failures[FAULT_COUNT];
static FaultStats stats;
static size_t read_cap, write_cap;
void fault_reset(void)
{
    memset(failures, 0, sizeof(failures)); memset(stats.calls, 0, sizeof(stats.calls));
    stats.written = 0; read_cap = write_cap = 0;
}
void fault_fail(FaultOperation operation, size_t call, int error)
{
    failures[operation] = (Failure){call, error, 0};
}
void fault_always(FaultOperation operation, int error)
{
    failures[operation] = (Failure){1, error, 1};
}
void fault_io_caps(size_t reads, size_t writes) { read_cap = reads; write_cap = writes; }
FaultStats fault_stats(void) { return stats; }
static int fails(FaultOperation operation)
{
    ++stats.calls[operation]; Failure failure = failures[operation];
    if (failure.call != 0 && (failure.always || failure.call == stats.calls[operation])) {
        errno = failure.error; return 1;
    }
    return 0;
}
void *test_malloc(size_t size)
{
    if (fails(FAULT_ALLOC)) return NULL;
    void *pointer = malloc(size); if (pointer != NULL) ++stats.allocations; return pointer;
}
void *test_calloc(size_t count, size_t size)
{
    if (fails(FAULT_ALLOC)) return NULL;
    void *pointer = calloc(count, size); if (pointer != NULL) ++stats.allocations; return pointer;
}
void test_free(void *pointer) { if (pointer != NULL) --stats.allocations; free(pointer); }
int test_open(const char *path, int flags, ...)
{
    if (fails(FAULT_OPEN)) return -1;
    int descriptor;
    if ((flags & O_CREAT) != 0) {
        va_list arguments; va_start(arguments, flags);
        mode_t mode = (mode_t)va_arg(arguments, int); va_end(arguments);
        descriptor = open(path, flags, mode);
    } else descriptor = open(path, flags);
    if (descriptor >= 0) ++stats.descriptors;
    return descriptor;
}
int test_openat(int directory, const char *path, int flags, ...)
{
    if (fails(FAULT_OPEN)) return -1;
    int descriptor;
    if ((flags & O_CREAT) != 0) {
        va_list arguments; va_start(arguments, flags);
        mode_t mode = (mode_t)va_arg(arguments, int); va_end(arguments);
        descriptor = openat(directory, path, flags, mode);
    } else descriptor = openat(directory, path, flags);
    if (descriptor >= 0) ++stats.descriptors;
    return descriptor;
}
ssize_t test_pread(int descriptor, void *buffer, size_t count, off_t offset)
{
    if (fails(FAULT_READ)) return errno == 0 ? 0 : -1;
    if (read_cap != 0 && count > read_cap) count = read_cap;
    return pread(descriptor, buffer, count, offset);
}
ssize_t test_write(int descriptor, const void *buffer, size_t count)
{
    if (fails(FAULT_WRITE)) return errno == 0 ? 0 : -1;
    if (write_cap != 0 && count > write_cap) count = write_cap;
    ssize_t amount = write(descriptor, buffer, count);
    if (amount > 0) stats.written += (size_t)amount;
    return amount;
}
int test_fsync(int descriptor) { return fails(FAULT_SYNC) ? -1 : fsync(descriptor); }
int test_flock(int descriptor, int operation) { return fails(FAULT_LOCK) ? -1 : flock(descriptor, operation); }
int test_close(int descriptor)
{
    int injected = fails(FAULT_CLOSE), error = errno;
    int status = close(descriptor);
    if (status == 0) --stats.descriptors;
    /* Model a descriptor consumed by close despite an error; never retry it. */
    if (injected) { errno = error; return -1; }
    return status;
}
