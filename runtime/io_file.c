#include "runtime_internal.h"

#ifdef _WIN32
// _read and _write take at most INT_MAX bytes; a larger count truncated to 32 bits could become 0, read as end of file
static unsigned int io_chunk(int64_t count)
{
    return count > INT32_MAX ? (unsigned int)INT32_MAX : (unsigned int)count;
}
#endif

static int64_t write_all(int fd, const char* data, int64_t count)
{
    int64_t done = 0;
    while (done < count)
    {
#ifdef _WIN32
        const int64_t written = _write(fd, data + done, io_chunk(count - done));
#else
        const int64_t written = write(fd, data + done, (size_t)(count - done));
        if (written < 0 && errno == EINTR) continue;
#endif
        if (written <= 0) return done > 0 ? done : written;
        done += written;
    }
    return done;
}

// Requests run in the order they were made: two writes to the console must not swap.
static void queue_request(djinn_io_request_t* req)
{
#ifdef _WIN32
    EnterCriticalSection(&djinn_rt.file_io_mutex);
#else
    pthread_mutex_lock(&djinn_rt.file_io_mutex);
#endif
    djinn_io_request_t** last = &djinn_rt.io_pending;
    while (*last) last = &(*last)->next;
    req->next = NULL;
    *last = req;
#ifdef _WIN32
    WakeConditionVariable(&djinn_rt.file_io_cond);
    LeaveCriticalSection(&djinn_rt.file_io_mutex);
#else
    pthread_cond_signal(&djinn_rt.file_io_cond);
    pthread_mutex_unlock(&djinn_rt.file_io_mutex);
#endif
}

#ifdef _WIN32
DWORD WINAPI djinn_file_io_thread_func(LPVOID arg)
{
#else
    void* djinn_file_io_thread_func(void* arg)
    {


#endif
    (void)arg;
    while (djinn_rt.running)
    {
        // sleeps until a request is queued: an idle program must not wake this thread
#ifdef _WIN32
        EnterCriticalSection(&djinn_rt.file_io_mutex);
        while (!djinn_rt.io_pending && djinn_rt.running)
        {
            SleepConditionVariableCS(&djinn_rt.file_io_cond, &djinn_rt.file_io_mutex, INFINITE);
        }
#else
        pthread_mutex_lock(&djinn_rt.file_io_mutex);
        while (!djinn_rt.io_pending && djinn_rt.running)
        {
            pthread_cond_wait(&djinn_rt.file_io_cond, &djinn_rt.file_io_mutex);
        }
#endif

        djinn_io_request_t* req = djinn_rt.running ? djinn_rt.io_pending : NULL;
        if (req)
        {
            djinn_rt.io_pending = req->next;
        }

#ifdef _WIN32
        LeaveCriticalSection(&djinn_rt.file_io_mutex);
#else
        pthread_mutex_unlock(&djinn_rt.file_io_mutex);
#endif

        if (req)
        {
            if (req->type == DJINN_IO_FILE_READ)
            {
#ifdef _WIN32
                req->result = _read(req->fd, req->buffer, io_chunk(req->count));
#else
                req->result = read(req->fd, req->buffer, (size_t)req->count);
#endif
            }
            else if (req->type == DJINN_IO_FILE_WRITE)
            {
                req->result = write_all(req->fd, (const char*)req->buffer, req->count);
            }
            req->completed = 1;

            if (req->waiting_coro)
            {
                djinn_post_ready(req->waiting_coro);
            }
            __djinn_free(req);
        }
    }

#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

int64_t __djinn_async_read(int fd, void* buf, int64_t count, void* coro)
{
    DJINN_ASSERT(coro, "coro handle is NULL");
    DJINN_ASSERT(buf, "buf is NULL");
    DJINN_ASSERT(count > 0, "count <= 0");

    djinn_io_request_t* req = __djinn_alloc_zeroed(sizeof(djinn_io_request_t));
    if (!req) return -1;

    req->type = DJINN_IO_FILE_READ;
    req->fd = fd;
    req->buffer = buf;
    req->count = count;
    req->waiting_coro = coro;

    // the coroutine stays off the ready queue until the I/O thread posts it: await returns only once the I/O is done
    __djinn_mark_waiting(coro);

    queue_request(req);

    return 0;
}

int64_t __djinn_async_write(int fd, void* buf, int64_t count, void* coro)
{
    DJINN_ASSERT(coro, "coro handle is NULL");
    DJINN_ASSERT(buf, "buf is NULL");
    DJINN_ASSERT(count > 0, "count <= 0");

    djinn_io_request_t* req = __djinn_alloc_zeroed(sizeof(djinn_io_request_t));
    if (!req) return -1;

    req->type = DJINN_IO_FILE_WRITE;
    req->fd = fd;
    req->buffer = buf;
    req->count = count;
    req->waiting_coro = coro;

    // the coroutine stays off the ready queue until the I/O thread posts it: await returns only once the I/O is done
    __djinn_mark_waiting(coro);

    queue_request(req);

    return 0;
}

