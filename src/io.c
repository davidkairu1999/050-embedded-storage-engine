#include "internal.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static DbStatus path_error(int error)
{
    if (error == EEXIST) return DB_EXISTS;
    if (error == ENOENT) return DB_NOT_FOUND;
    if (error == ELOOP || error == ENOTDIR) return DB_INVALID;
    return DB_IO;
}
DbStatus io_size(int fd, size_t *size)
{
    struct stat st;
    if (fstat(fd, &st) != 0) return DB_IO;
    if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid()) return DB_INVALID;
    if (st.st_size < 0 || (uintmax_t)st.st_size > DB_MAX_FILE) return DB_LIMIT;
    *size = (size_t)st.st_size;
    return DB_OK;
}
DbStatus io_path(const char *path, int create, int *fd, int *parent)
{
    if (path == NULL) return DB_INVALID;
    size_t length = 0;
    while (length <= DB_MAX_PATH && path[length] != '\0') ++length;
    if (length == 0 || length > DB_MAX_PATH) return DB_INVALID;
    char copy[DB_MAX_PATH + 1]; memcpy(copy, path, length + 1);
    size_t start = path[0] == '/' ? 1 : 0;
    /* Validate every supplied component before opening anything. */
    for (size_t i = start; i <= length; ++i) {
        if (i != length && copy[i] != '/') continue;
        size_t n = i - start;
        if (n == 0 || n > 255 || (n == 1 && copy[start] == '.') ||
            (n == 2 && copy[start] == '.' && copy[start + 1] == '.')) return DB_INVALID;
        start = i + 1;
    }
    int directory = open(path[0] == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0) return path_error(errno);
    char *component = copy + (path[0] == '/' ? 1 : 0);
    char *separator;
    while ((separator = strchr(component, '/')) != NULL) {
        *separator = '\0';
        int next = openat(directory, component, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        int error = errno;
        int closed = close(directory); /* Do not retry close after EINTR. */
        if (next < 0) return path_error(error);
        if (closed != 0) { (void)close(next); return DB_IO; }
        directory = next;
        component = separator + 1;
    }
    int flags = O_RDWR | O_APPEND | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
    if (create) flags |= O_CREAT | O_EXCL;
    int file = openat(directory, component, flags, 0600);
    if (file < 0) { int error = errno; (void)close(directory); return path_error(error); }
    size_t size;
    DbStatus status = io_size(file, &size);
    if (status == DB_OK && flock(file, LOCK_EX | LOCK_NB) != 0)
        status = (errno == EWOULDBLOCK || errno == EAGAIN) ? DB_BUSY : DB_IO;
    if (status != DB_OK) { (void)close(file); (void)close(directory); return status; }
    *fd = file; *parent = directory;
    return DB_OK;
}
DbStatus io_read(int fd, void *out, size_t length, size_t offset)
{
    unsigned char *bytes = out;
    unsigned interruptions = 0;
    while (length != 0) {
        ssize_t got = pread(fd, bytes, length, (off_t)offset);
        if (got < 0) {
            if (errno == EINTR && interruptions++ < 32) continue;
            return DB_IO;
        }
        if (got == 0) return DB_CORRUPT;
        size_t n = (size_t)got;
        bytes += n; offset += n; length -= n;
    }
    return DB_OK;
}
DbStatus io_write(int fd, const void *data, size_t length)
{
    const unsigned char *bytes = data;
    unsigned interruptions = 0;
    while (length != 0) {
        ssize_t wrote = write(fd, bytes, length);
        if (wrote < 0) {
            if (errno == EINTR && interruptions++ < 32) continue;
            return DB_UNCERTAIN;
        }
        if (wrote == 0) return DB_UNCERTAIN;
        size_t n = (size_t)wrote;
        bytes += n; length -= n;
    }
    return DB_OK;
}
