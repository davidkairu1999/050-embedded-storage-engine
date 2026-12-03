#ifndef P100_DB_FAULTS_H
#define P100_DB_FAULTS_H
#include <fcntl.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/types.h>
#include <unistd.h>
typedef enum { FAULT_ALLOC, FAULT_OPEN, FAULT_READ, FAULT_WRITE, FAULT_SYNC,
               FAULT_LOCK, FAULT_CLOSE, FAULT_COUNT } FaultOperation;
typedef struct { size_t calls[FAULT_COUNT], allocations, descriptors, written; } FaultStats;
void fault_reset(void);
void fault_fail(FaultOperation operation, size_t call, int error);
void fault_always(FaultOperation operation, int error);
void fault_io_caps(size_t read_cap, size_t write_cap);
FaultStats fault_stats(void);
void *test_malloc(size_t size);
void *test_calloc(size_t count, size_t size);
void test_free(void *pointer);
int test_open(const char *path, int flags, ...);
int test_openat(int directory, const char *path, int flags, ...);
ssize_t test_pread(int descriptor, void *buffer, size_t count, off_t offset);
ssize_t test_write(int descriptor, const void *buffer, size_t count);
int test_fsync(int descriptor);
int test_flock(int descriptor, int operation);
int test_close(int descriptor);
#ifdef P100_FAULT_WRAP
#define malloc test_malloc
#define calloc test_calloc
#define free test_free
#define open test_open
#define openat test_openat
#define pread test_pread
#define write test_write
#define fsync test_fsync
#define flock test_flock
#define close test_close
#endif
#endif
