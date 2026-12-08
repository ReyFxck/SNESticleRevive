#ifndef ZIPTEST_FILEXIO_H
#define ZIPTEST_FILEXIO_H
int fileXioOpen(const char *path, int flags, int mode);
int fileXioLseek(int fd, int offset, int whence);
int fileXioRead(int fd, void *buffer, int size);
int fileXioClose(int fd);
#endif
