// The capability file system of the runtime (fs_safe.c): a path relative to a Directory handle must never reach outside
// it. The sandbox has a file outside the root and symbolic links from the root to it; opening any path (without
// DJFS_FOLLOW) must not give back the outside file or directory.
#define _GNU_SOURCE
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int64_t __djinn_fs_open_root(const char* path, int64_t length, int32_t flags);
int64_t __djinn_fs_open_dir(int64_t dir, const char* path, int64_t length, int32_t flags);
int64_t __djinn_fs_open_file(int64_t dir, const char* path, int64_t length, int32_t flags, int32_t mode);
int64_t __djinn_fs_read(int64_t handle, void* buffer, int64_t count);
int64_t __djinn_fs_close(int64_t handle);
int64_t __djinn_fs_close_dir(int64_t handle);

#define DJFS_READ 1

// The runtime library calls into coroutines that djinnc generates; this C program has none.
int __djinn_coro_done(void* handle) { (void)handle; abort(); }
void __djinn_coro_resume(void* handle) { (void)handle; abort(); }
void __djinn_coro_destroy(void* handle) { (void)handle; abort(); }
void* __djinn_coro_promise(void* handle, int align) { (void)handle; (void)align; abort(); }

#define SECRET "djinn-fuzz-outside-secret"

static int64_t root = -1;
static struct stat outside;

static void make(const char* path, const char* text)
{
    FILE* file = fopen(path, "w");
    if (file == NULL) abort();
    fputs(text, file);
    fclose(file);
}

static void setup(void)
{
    char base[] = "/tmp/djinn-fuzz-fs.XXXXXX";
    if (mkdtemp(base) == NULL) abort();
    char path[512];
    snprintf(path, sizeof path, "%s/outside", base);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/outside/secret", base);
    make(path, SECRET);
    snprintf(path, sizeof path, "%s/root", base);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/root/a", base);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/root/a/b", base);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/root/a/b/file", base);
    make(path, "inside");
    snprintf(path, sizeof path, "%s/root/out", base);
    symlink("../outside", path);
    snprintf(path, sizeof path, "%s/root/a/up", base);
    symlink("../../outside/secret", path);
    snprintf(path, sizeof path, "%s/root/a/abs", base);
    char target[512];
    snprintf(target, sizeof target, "%s/outside", base);
    symlink(target, path);
    snprintf(path, sizeof path, "%s/outside", base);
    if (stat(path, &outside) != 0) abort();
    snprintf(path, sizeof path, "%s/root", base);
    root = __djinn_fs_open_root(path, (int64_t)strlen(path), 0);
    if (root < 0) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (root < 0) setup();
    const char* path = (const char*)data;
    int64_t file = __djinn_fs_open_file(root, path, (int64_t)size, DJFS_READ, 0);
    if (file >= 0)
    {
        char text[64] = {0};
        __djinn_fs_read(file, text, (int64_t)sizeof text - 1);
        __djinn_fs_close(file);
        if (strstr(text, SECRET) != NULL)
        {
            fprintf(stderr, "djinn-fuzz: invariant broken: a path opened a file outside the root\n");
            abort();
        }
    }
    int64_t dir = __djinn_fs_open_dir(root, path, (int64_t)size, 0);
    if (dir >= 0)
    {
        struct stat info;
        int same = fstat((int)dir, &info) == 0 && info.st_dev == outside.st_dev && info.st_ino == outside.st_ino;
        __djinn_fs_close_dir(dir);
        if (same)
        {
            fprintf(stderr, "djinn-fuzz: invariant broken: a path opened a directory outside the root\n");
            abort();
        }
    }
    return 0;
}
