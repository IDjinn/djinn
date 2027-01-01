#include "runtime_internal.h"

djinn_runtime_t djinn_rt;
static void stop_background_workers(void);
void __djinn_runtime_ensure(void);
static djinn_coro_entry_t* coro_table = NULL;
static size_t coro_table_capacity = 0;
static size_t coro_table_count = 0;

#ifdef _WIN32
LPFN_ACCEPTEX djinn_pfn_accept_ex = NULL;
LPFN_CONNECTEX djinn_pfn_connect_ex = NULL;
#endif

// Coroutine frames are kept in a small cache of free lists instead of going back to malloc. A cached frame is never
// freed, so AddressSanitizer (and valgrind) could not see a use after free, a double free or a resume of a destroyed
// coroutine, and the rounding up to a 64-byte class would hide small overflows. Under a sanitizer, or with
// -DDJINN_NO_FRAME_CACHE, every frame goes straight to malloc/free with its exact size, so those bugs are reported.
// (C has no `if constexpr`: this is decided by the preprocessor, so the cache costs nothing when it is off.)
#if defined(DJINN_NO_FRAME_CACHE) || defined(__SANITIZE_ADDRESS__)
#define DJINN_FRAME_CACHE_ENABLED 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define DJINN_FRAME_CACHE_ENABLED 0
#endif
#endif
#ifndef DJINN_FRAME_CACHE_ENABLED
#define DJINN_FRAME_CACHE_ENABLED 1
#endif

#if DJINN_FRAME_CACHE_ENABLED
#define DJINN_FRAME_GRANULE 64
#define DJINN_FRAME_CLASSES 32
#define DJINN_FRAME_CACHE 64

static void* frame_cache[DJINN_FRAME_CLASSES];
static int frame_cached[DJINN_FRAME_CLASSES];
static int frame_lock = 0;

static void frame_lock_acquire(void)
{
    int expected = 0;
    while (!__atomic_compare_exchange_n(&frame_lock, &expected, 1, 1, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
    {
        expected = 0;
    }
}

static void frame_lock_release(void)
{
    __atomic_store_n(&frame_lock, 0, __ATOMIC_RELEASE);
}

static size_t frame_class(size_t size)
{
    return (size + DJINN_FRAME_GRANULE - 1) / DJINN_FRAME_GRANULE;
}

void* __djinn_coro_alloc(size_t size)
{
    const size_t size_class = frame_class(size);
    void* frame = NULL;
    if (size_class > 0 && size_class <= DJINN_FRAME_CLASSES)
    {
        frame_lock_acquire();
        frame = frame_cache[size_class - 1];
        if (frame)
        {
            frame_cache[size_class - 1] = *(void**)frame;
            frame_cached[size_class - 1]--;
        }
        frame_lock_release();
        if (!frame)
        {
            frame = malloc(size_class * DJINN_FRAME_GRANULE);
        }
    }
    else
    {
        frame = malloc(size);
    }
    DJINN_ASSERT(frame, "Out of memory");
    DJINN_TRACE("allocated coroutine frame of %zu bytes at %p", size, frame);
    return frame;
}

void __djinn_coro_free(void* frame, size_t size)
{
    if (!frame) return;
    DJINN_TRACE("released coroutine frame of %zu bytes at %p", size, frame);
    const size_t size_class = frame_class(size);
    if (size_class > 0 && size_class <= DJINN_FRAME_CLASSES)
    {
        frame_lock_acquire();
        if (frame_cached[size_class - 1] < DJINN_FRAME_CACHE)
        {
            *(void**)frame = frame_cache[size_class - 1];
            frame_cache[size_class - 1] = frame;
            frame_cached[size_class - 1]++;
            frame = NULL;
        }
        frame_lock_release();
    }
    free(frame);
}

static void release_frame_cache(void)
{
    frame_lock_acquire();
    for (int i = 0; i < DJINN_FRAME_CLASSES; i++)
    {
        void* frame = frame_cache[i];
        while (frame)
        {
            void* next = *(void**)frame;
            free(frame);
            frame = next;
        }
        frame_cache[i] = NULL;
        frame_cached[i] = 0;
    }
    frame_lock_release();
}

#else

void* __djinn_coro_alloc(size_t size)
{
    void* frame = malloc(size);
    DJINN_ASSERT(frame, "Out of memory");
    DJINN_TRACE("allocated coroutine frame of %zu bytes at %p", size, frame);
    return frame;
}

void __djinn_coro_free(void* frame, size_t size)
{
    if (!frame) return;
    DJINN_TRACE("released coroutine frame of %zu bytes at %p", size, frame);
    free(frame);
}

static void release_frame_cache(void) {}

#endif

void djinn_init_queue(djinn_task_queue_t* q)
{
    q->items = NULL;
    q->capacity = 0;
    q->head = 0;
    q->count = 0;
#ifdef _WIN32
    InitializeCriticalSection(&q->mutex);
    InitializeConditionVariable(&q->cond);
#else
    pthread_mutex_init(&q->mutex, NULL);
    pthread_cond_init(&q->cond, NULL);
#endif
}

void djinn_destroy_queue(djinn_task_queue_t* q)
{
    free(q->items);
    q->items = NULL;
    q->capacity = 0;
    q->head = 0;
    q->count = 0;
#ifdef _WIN32
    DeleteCriticalSection(&q->mutex);
#else
    pthread_mutex_destroy(&q->mutex);
    pthread_cond_destroy(&q->cond);
#endif
}

static void grow_queue(djinn_task_queue_t* q)
{
    const int capacity = q->capacity ? q->capacity * 2 : 64;
    void** items = (void**)malloc(sizeof(void*) * (size_t)capacity);
    DJINN_ASSERT(items, "Out of memory");
    for (int i = 0; i < q->count; i++)
    {
        items[i] = q->items[(q->head + i) & (q->capacity - 1)];
    }
    free(q->items);
    q->items = items;
    q->capacity = capacity;
    q->head = 0;
}

static void* take_task(djinn_task_queue_t* q)
{
    if (q->count == 0) return NULL;
    void* handle = q->items[q->head];
    q->head = (q->head + 1) & (q->capacity - 1);
    q->count--;
    return handle;
}

void djinn_enqueue_task(djinn_task_queue_t* q, void* handle)
{
#ifdef _WIN32
    EnterCriticalSection(&q->mutex);
#else
    pthread_mutex_lock(&q->mutex);
#endif

    if (q->count == q->capacity)
    {
        grow_queue(q);
    }
    q->items[(q->head + q->count) & (q->capacity - 1)] = handle;
    q->count++;

#ifdef _WIN32
    WakeConditionVariable(&q->cond);
    LeaveCriticalSection(&q->mutex);
#else
    pthread_cond_signal(&q->cond);
    pthread_mutex_unlock(&q->mutex);
#endif
}

void* djinn_dequeue_task(djinn_task_queue_t* q)
{
#ifdef _WIN32
    EnterCriticalSection(&q->mutex);
#else
    pthread_mutex_lock(&q->mutex);
#endif

    void* handle = take_task(q);

#ifdef _WIN32
    LeaveCriticalSection(&q->mutex);
#else
    pthread_mutex_unlock(&q->mutex);
#endif

    return handle;
}

void* djinn_dequeue_task_blocking(djinn_task_queue_t* q, _Atomic int* shutdown)
{
#ifdef _WIN32
    EnterCriticalSection(&q->mutex);
    while (q->count == 0 && !(*shutdown))
    {
        SleepConditionVariableCS(&q->cond, &q->mutex, 100);
    }
#else
    pthread_mutex_lock(&q->mutex);
    while (q->count == 0 && !(*shutdown))
    {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100000000; // 100ms
        if (ts.tv_nsec >= 1000000000)
        {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
        pthread_cond_timedwait(&q->cond, &q->mutex, &ts);
    }
#endif

    void* handle = take_task(q);

#ifdef _WIN32
    LeaveCriticalSection(&q->mutex);
#else
    pthread_mutex_unlock(&q->mutex);
#endif

    return handle;
}

static size_t coro_slot(void* handle, size_t capacity)
{
    // Fibonacci hashing of the frame address; the low bits are alignment and carry no entropy.
    return (size_t)((((uint64_t)(uintptr_t)handle >> 4) * 0x9E3779B97F4A7C15ull) >> 32) & (capacity - 1);
}

static djinn_coro_entry_t* find_coro(void* handle)
{
    if (coro_table_count == 0) return NULL;
    const size_t mask = coro_table_capacity - 1;
    for (size_t i = coro_slot(handle, coro_table_capacity);; i = (i + 1) & mask)
    {
        if (coro_table[i].handle == handle) return &coro_table[i];
        if (coro_table[i].handle == NULL) return NULL;
    }
}

static djinn_coro_entry_t* place_coro(void* handle)
{
    const size_t mask = coro_table_capacity - 1;
    size_t i = coro_slot(handle, coro_table_capacity);
    while (coro_table[i].handle != NULL)
    {
        i = (i + 1) & mask;
    }
    coro_table[i].handle = handle;
    coro_table_count++;
    return &coro_table[i];
}

static void grow_coro_table(void)
{
    djinn_coro_entry_t* previous = coro_table;
    const size_t previous_capacity = coro_table_capacity;
    coro_table_capacity = previous_capacity ? previous_capacity * 2 : 64;
    coro_table = (djinn_coro_entry_t*)calloc(coro_table_capacity, sizeof(djinn_coro_entry_t));
    DJINN_ASSERT(coro_table, "Out of memory");
    coro_table_count = 0;
    for (size_t i = 0; i < previous_capacity; i++)
    {
        if (previous[i].handle)
        {
            *place_coro(previous[i].handle) = previous[i];
        }
    }
    free(previous);
}

static djinn_coro_entry_t* insert_coro(void* handle)
{
    djinn_coro_entry_t* found = find_coro(handle);
    if (found) return found;
    if ((coro_table_count + 1) * 2 > coro_table_capacity)
    {
        grow_coro_table();
    }
    return place_coro(handle);
}

static void release_coro(djinn_coro_entry_t* entry)
{
    if (entry->parent || entry->waiting || entry->context) return;
    const size_t mask = coro_table_capacity - 1;
    size_t hole = (size_t)(entry - coro_table);
    // Backward-shift deletion: an entry moves into the hole when the hole lies between its home slot and its slot.
    for (size_t i = (hole + 1) & mask; coro_table[i].handle != NULL; i = (i + 1) & mask)
    {
        const size_t home = coro_slot(coro_table[i].handle, coro_table_capacity);
        if (((i - home) & mask) >= ((i - hole) & mask))
        {
            coro_table[hole] = coro_table[i];
            hole = i;
        }
    }
    coro_table[hole].handle = NULL;
    coro_table[hole].parent = NULL;
    coro_table[hole].waiting = 0;
    coro_table[hole].context = NULL;
    coro_table_count--;
}

static void release_coro_table(void)
{
    for (size_t i = 0; i < coro_table_capacity; i++) djinn_context_release(coro_table[i].context);
    free(coro_table);
    coro_table = NULL;
    coro_table_capacity = 0;
    coro_table_count = 0;
}

void __djinn_mark_waiting(void* handle)
{
    insert_coro(handle)->waiting = 1;
}

int djinn_is_in_waiting_set(void* handle)
{
    const djinn_coro_entry_t* entry = find_coro(handle);
    return entry && entry->waiting;
}

int djinn_is_waiting(void* handle)
{
    djinn_coro_entry_t* entry = find_coro(handle);
    if (!entry || !entry->waiting) return 0;
    entry->waiting = 0;
    release_coro(entry);
    return 1;
}

void djinn_remove_from_waiting(void* handle)
{
    djinn_is_waiting(handle);
}

static void* pop_continuation(void* child)
{
    djinn_coro_entry_t* entry = find_coro(child);
    if (!entry || !entry->parent) return NULL;
    void* parent = entry->parent;
    entry->parent = NULL;
    release_coro(entry);
    return parent;
}

/* A task that starts gets the task-local values of the one that starts it (AsyncLocal). An entry left by a coroutine that
 * was destroyed at the same address is overwritten too. */
static void inherit_context(void* handle)
{
    if (!djinn_contexts_used() || djinn_is_in_waiting_set(handle)) return;
    djinn_context_t* context = djinn_context_current();
    djinn_coro_entry_t* entry = context ? insert_coro(handle) : find_coro(handle);
    if (!entry) return;
    djinn_context_release(entry->context);
    entry->context = context;
    if (!context) release_coro(entry);
}

/* Runs a coroutine until it suspends or ends, with its own task-local values as the current ones. */
static void resume_coro(void* handle)
{
    djinn_context_t* outer = NULL;
    if (djinn_contexts_used())
    {
        djinn_coro_entry_t* entry = find_coro(handle);
        djinn_context_t* context = entry ? entry->context : NULL;
        if (entry)
        {
            entry->context = NULL;
            release_coro(entry);
        }
        outer = djinn_context_swap(context);
    }
    __djinn_task_depth++;
    __djinn_coro_resume(handle);
    __djinn_task_depth--;
    // the first value may have been set just now, by this coroutine
    if (djinn_contexts_used())
    {
        djinn_context_t* context = djinn_context_swap(outer);
        if (context && !__djinn_coro_done(handle)) insert_coro(handle)->context = context;
        else djinn_context_release(context);
    }
}

void __djinn_await(void* child_handle, void* parent_handle)
{
    DJINN_ASSERT(child_handle, "child handle is NULL");
    DJINN_ASSERT(parent_handle, "parent handle is NULL");

    inherit_context(child_handle);
    insert_coro(child_handle)->parent = parent_handle;
    __djinn_mark_waiting(parent_handle);

    if (!djinn_is_in_waiting_set(child_handle))
    {
        djinn_enqueue_task(&djinn_rt.ready_queue, child_handle);
    }
}


#ifdef _WIN32
DWORD WINAPI djinn_worker_thread(LPVOID arg)
{
#else
    void* djinn_worker_thread(void* arg)
    {

#endif
    djinn_thread_pool_t* pool = (djinn_thread_pool_t*)arg;

    while (!pool->shutdown)
    {
        void* handle = djinn_dequeue_task_blocking(&pool->queue, &pool->shutdown);
        if (!handle) continue;

        if (!__djinn_coro_done(handle))
        {
            resume_coro(handle);
            if (!__djinn_coro_done(handle))
            {
                djinn_enqueue_task(&pool->queue, handle);
            }
            else
            {
                __djinn_coro_destroy(handle);
            }
        }
    }

#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

#define DJINN_MAX_THREADS 256

static int parse_thread_count(const char* text, int* out)
{
    if (!text || !*text) return 0;
    char* end = NULL;
    long value = strtol(text, &end, 10);
    while (end && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) end++;
    if (!end || *end != '\0' || value < 0 || value > DJINN_MAX_THREADS) return 0;
    *out = (int)value;
    return 1;
}

/* Thread count precedence: DJINN_THREADS env var > "threads=N" in runtime.properties > value
 * compiled into the program (attribute / .proj / default). Invalid values are ignored. */
static int djinn_resolve_thread_count(int compiled)
{
    int value;
    if (parse_thread_count(getenv("DJINN_THREADS"), &value)) return value;

    FILE* file = fopen("runtime.properties", "r");
    if (file)
    {
        char line[128];
        while (fgets(line, sizeof(line), file))
        {
            if (strncmp(line, "threads", 7) != 0) continue;
            const char* rest = line + 7;
            while (*rest == ' ' || *rest == '\t') rest++;
            if (*rest != '=') continue;
            rest++;
            while (*rest == ' ' || *rest == '\t') rest++;
            if (parse_thread_count(rest, &value))
            {
                fclose(file);
                return value;
            }
        }
        fclose(file);
    }
    return compiled;
}

static int djinn_logical_cores(void)
{
#ifdef _WIN32
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    int cores = (int)info.dwNumberOfProcessors;
#else
    long found = sysconf(_SC_NPROCESSORS_ONLN);
    int cores = found > 0 ? (int)found : 1;
#endif
    if (cores < 1) cores = 1;
    return cores > DJINN_MAX_THREADS ? DJINN_MAX_THREADS : cores;
}

/* Worker threads are started only when something schedules coroutines onto the pool. Today every coroutine runs on
 * the event-loop thread (drain_ready_queue) and nothing enqueues to pool.queue, so idle workers would only burn
 * resources. The configured count is still resolved and kept in pool.configured_threads. */
#define DJINN_SCHEDULE_ON_POOL 0

void __djinn_runtime_ensure(void)
{
    if (!djinn_rt.running) __djinn_runtime_init(0);
}

void __djinn_runtime_init(int num_threads)
{
    num_threads = djinn_resolve_thread_count(num_threads);
    if (num_threads <= 0) num_threads = djinn_logical_cores();
    memset(&djinn_rt, 0, sizeof(djinn_rt));
    logger = logger_get("RUNTIME", 1, LOG_TRACE);
    logger_configure_from_properties(logger, "runtime.properties");
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    // Initialize Winsock
    WSADATA wsadata;
    const int wsa_err = WSAStartup(MAKEWORD(2, 2), &wsadata);
    DJINN_ASSERT(wsa_err == 0, "WSAStartup failed");
#endif

    djinn_init_queue(&djinn_rt.ready_queue);
    djinn_init_queue(&djinn_rt.pool.queue);

    // File I/O mutex and the condition its thread sleeps on
#ifdef _WIN32
    InitializeCriticalSection(&djinn_rt.file_io_mutex);
    InitializeConditionVariable(&djinn_rt.file_io_cond);
#else
    pthread_mutex_init(&djinn_rt.file_io_mutex, NULL);
    pthread_cond_init(&djinn_rt.file_io_cond, NULL);
#endif

    // Socket mutex
#ifdef _WIN32
    InitializeCriticalSection(&djinn_rt.socket_mutex);
#else
    pthread_mutex_init(&djinn_rt.socket_mutex, NULL);
#endif

    djinn_rt.running = 1;
    djinn_rt.pool.shutdown = 0;

#ifdef _WIN32
    djinn_rt.iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    DJINN_ASSERT(djinn_rt.iocp != NULL, "CreateIoCompletionPort failed");

    {
        const SOCKET tmp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (tmp != INVALID_SOCKET)
        {
            DWORD bytes;
            GUID guid_acceptex = WSAID_ACCEPTEX;
            GUID guid_connectex = WSAID_CONNECTEX;
            WSAIoctl(tmp, SIO_GET_EXTENSION_FUNCTION_POINTER,
                     &guid_acceptex, sizeof(guid_acceptex),
                     &djinn_pfn_accept_ex, sizeof(djinn_pfn_accept_ex), &bytes, NULL, NULL);
            WSAIoctl(tmp, SIO_GET_EXTENSION_FUNCTION_POINTER,
                     &guid_connectex, sizeof(guid_connectex),
                     &djinn_pfn_connect_ex, sizeof(djinn_pfn_connect_ex), &bytes, NULL, NULL);
            closesocket(tmp);
        }
        DJINN_ASSERT(djinn_pfn_accept_ex != NULL, "Failed to load AcceptEx");
        DJINN_ASSERT(djinn_pfn_connect_ex != NULL, "Failed to load ConnectEx");
    }
#else
    djinn_rt.epoll_fd = epoll_create1(0);
    DJINN_ASSERT(djinn_rt.epoll_fd >= 0, "epoll_create1 failed");
    djinn_rt.wake_fd = eventfd(0, EFD_CLOEXEC);
    DJINN_ASSERT(djinn_rt.wake_fd >= 0, "eventfd failed");
    {
        // no request: the poller skips the event and sees that the runtime stopped
        struct epoll_event wake = { .events = EPOLLIN, .data.ptr = NULL };
        const int added = epoll_ctl(djinn_rt.epoll_fd, EPOLL_CTL_ADD, djinn_rt.wake_fd, &wake);
        DJINN_ASSERT(added == 0, "epoll_ctl for the wake event failed");
    }
#endif

    djinn_rt.pool.configured_threads = num_threads;
#if DJINN_SCHEDULE_ON_POOL
    if (num_threads > 0)
    {
        djinn_rt.pool.thread_count = num_threads;
#ifdef _WIN32
        djinn_rt.pool.threads = (HANDLE*)malloc(sizeof(HANDLE) * num_threads);
        DJINN_ASSERT(djinn_rt.pool.threads, "Out of memory");
        for (int i = 0; i < num_threads; i++)
        {
            djinn_rt.pool.threads[i] = CreateThread(NULL, 0, djinn_worker_thread, &djinn_rt.pool, 0, NULL);
        }
#else
        djinn_rt.pool.threads = (pthread_t*)malloc(sizeof(pthread_t) * num_threads);
        DJINN_ASSERT(djinn_rt.pool.threads, "Out of memory");
        for (int i = 0; i < num_threads; i++)
        {
            pthread_create(&djinn_rt.pool.threads[i], NULL, djinn_worker_thread, &djinn_rt.pool);
        }
#endif
    }
#endif

#ifdef _WIN32
    djinn_rt.file_io_thread = CreateThread(NULL, 0, djinn_file_io_thread_func, NULL, 0, NULL);
#else
    pthread_create(&djinn_rt.file_io_thread, NULL, djinn_file_io_thread_func, NULL);
#endif

    // ── Create socket poller thread ──
#ifdef _WIN32
    djinn_rt.socket_poller_thread = CreateThread(NULL, 0, djinn_socket_poller_thread_func, NULL, 0, NULL);
#else
    pthread_create(&djinn_rt.socket_poller_thread, NULL, djinn_socket_poller_thread_func, NULL);
#endif

    djinn_affinity_start();

    DJINN_TRACE("runtime initialized (threads=%d, iocp/epoll=active)", num_threads);
}

void __djinn_runtime_shutdown(void)
{
    DJINN_TRACE("runtime shutting down");
    stop_background_workers();
    djinn_rt.running = 0;
    djinn_rt.pool.shutdown = 1;

    for (int i = 0; i < djinn_rt.pool.thread_count; i++)
    {
#ifdef _WIN32
        WakeAllConditionVariable(&djinn_rt.pool.queue.cond);
#else
        pthread_cond_broadcast(&djinn_rt.pool.queue.cond);
#endif
    }

    for (int i = 0; i < djinn_rt.pool.thread_count; i++)
    {
#ifdef _WIN32
        WaitForSingleObject(djinn_rt.pool.threads[i], 5000);
        CloseHandle(djinn_rt.pool.threads[i]);
#else
        pthread_join(djinn_rt.pool.threads[i], NULL);
#endif
    }
    free(djinn_rt.pool.threads);
    djinn_rt.pool.threads = NULL;

    // The I/O threads sleep until there is work: wake them to see that the runtime stopped. The file thread's signal is
    // sent under its mutex, so it cannot fall between the thread's check and its wait.
#ifdef _WIN32
    EnterCriticalSection(&djinn_rt.file_io_mutex);
    WakeAllConditionVariable(&djinn_rt.file_io_cond);
    LeaveCriticalSection(&djinn_rt.file_io_mutex);
    WaitForSingleObject(djinn_rt.file_io_thread, 5000);
    CloseHandle(djinn_rt.file_io_thread);
#else
    pthread_mutex_lock(&djinn_rt.file_io_mutex);
    pthread_cond_broadcast(&djinn_rt.file_io_cond);
    pthread_mutex_unlock(&djinn_rt.file_io_mutex);
    pthread_join(djinn_rt.file_io_thread, NULL);
#endif

#ifdef _WIN32
    PostQueuedCompletionStatus(djinn_rt.iocp, 0, 0, NULL);
    WaitForSingleObject(djinn_rt.socket_poller_thread, 5000);
    CloseHandle(djinn_rt.socket_poller_thread);
    CloseHandle(djinn_rt.iocp);
#else
    {
        const uint64_t one = 1;
        const ssize_t written = write(djinn_rt.wake_fd, &one, sizeof(one));
        DJINN_ASSERT(written == (ssize_t)sizeof(one), "waking the socket poller failed");
    }
    pthread_join(djinn_rt.socket_poller_thread, NULL);
    close(djinn_rt.wake_fd);
    close(djinn_rt.epoll_fd);
#endif

    djinn_destroy_queue(&djinn_rt.ready_queue);
    djinn_destroy_queue(&djinn_rt.pool.queue);
    release_coro_table();
    release_frame_cache();
    djinn_locals_thread_end();

#ifdef _WIN32
    EnterCriticalSection(&djinn_rt.file_io_mutex);
#else
    pthread_mutex_lock(&djinn_rt.file_io_mutex);
#endif
    djinn_io_request_t* req = djinn_rt.io_pending;
    while (req)
    {
        djinn_io_request_t* next = req->next;
        __djinn_free(req);
        req = next;
    }
    djinn_rt.io_pending = NULL;
#ifdef _WIN32
    LeaveCriticalSection(&djinn_rt.file_io_mutex);
    DeleteCriticalSection(&djinn_rt.file_io_mutex);
    DeleteCriticalSection(&djinn_rt.socket_mutex);
#else
    pthread_mutex_unlock(&djinn_rt.file_io_mutex);
    pthread_mutex_destroy(&djinn_rt.file_io_mutex);
    pthread_cond_destroy(&djinn_rt.file_io_cond);
    pthread_mutex_destroy(&djinn_rt.socket_mutex);
#endif

#ifdef _WIN32
    WSACleanup();
#endif

    DJINN_TRACE("runtime shut down");
    logger_destroy_all();
    logger = NULL;
}

void __djinn_spawn(void* coro_handle)
{
    DJINN_ASSERT(coro_handle, "coro handle is NULL");
    __djinn_runtime_ensure();
    inherit_context(coro_handle);
    djinn_enqueue_task(&djinn_rt.ready_queue, coro_handle);
}

/* Starts a coroutine as a task of a group. */
void __djinn_scope_spawn(void* coro_handle, void* scope)
{
    DJINN_ASSERT(coro_handle, "coro handle is NULL");
    __djinn_runtime_ensure();
    djinn_context_t* current = djinn_context_current();
    djinn_context_t* context = djinn_context_with_scope(current, (djinn_scope_t*)scope);
    djinn_context_release(current);
    djinn_coro_entry_t* entry = insert_coro(coro_handle);
    djinn_context_release(entry->context);
    entry->context = context;
    djinn_enqueue_task(&djinn_rt.ready_queue, coro_handle);
}

/* Whether a suspended coroutine belongs to a group that was cancelled. */
int djinn_coro_cancelled(void* handle)
{
    const djinn_coro_entry_t* entry = find_coro(handle);
    djinn_scope_t* scope = entry ? djinn_context_scope(entry->context) : NULL;
    return scope && __djinn_scope_cancelled(scope);
}

/* Timers. Coroutines run on the event-loop thread, which is also the only thread that registers and fires timers,
 * so the list needs no lock. A sleeping coroutine is marked waiting (the loop does not re-enqueue it) and is put back
 * on the ready queue when its deadline passes; an idle loop sleeps until the next deadline instead of spinning. */
typedef struct djinn_timer
{
    void* coro;
    int64_t deadline_ms;
    void* scope; // it waits for a change in this group, until the deadline; cancelling does not end it
    struct djinn_timer* next;
} djinn_timer_t;

static djinn_timer_t* djinn_timers = NULL;

/* Monotonic milliseconds, cheap but coarse (about 15 ms on Windows): for timeouts and statistics that do not need precision. */
int64_t __djinn_monotonic_ms(void)
{
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
#ifdef CLOCK_MONOTONIC_COARSE
    clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

/* Monotonic milliseconds from the high resolution clock: what timers use, so that a delay never ends early. */
int64_t __djinn_monotonic_precise_ms(void)
{
#ifdef _WIN32
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (int64_t)(counter.QuadPart / frequency.QuadPart * 1000 + counter.QuadPart % frequency.QuadPart * 1000 / frequency.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

/* Monotonic microseconds from the high resolution clock: for measuring elapsed time (std::sys::Instant). */
int64_t __djinn_monotonic_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (int64_t)(counter.QuadPart / frequency.QuadPart * 1000000 + counter.QuadPart % frequency.QuadPart * 1000000 / frequency.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
#endif
}

static int64_t add_timer(int64_t deadline_ms, void* scope, void* coro)
{
    DJINN_ASSERT(coro, "coro handle is NULL");
    djinn_timer_t* timer = (djinn_timer_t*)malloc(sizeof(djinn_timer_t));
    if (!timer) return -1;
    timer->coro = coro;
    timer->deadline_ms = deadline_ms;
    timer->scope = scope;
    timer->next = djinn_timers;
    djinn_timers = timer;
    __djinn_mark_waiting(coro);
    return 0;
}

int64_t __djinn_async_sleep(int64_t milliseconds, void* coro)
{
    if (djinn_task_cancelled()) return -1;
    return add_timer(__djinn_monotonic_precise_ms() + (milliseconds > 0 ? milliseconds : 0) + 1, NULL, coro);
}

/* The coroutine, which suspends right after, resumes at the next __djinn_scope_notify or when the time passes (never
 * when it is negative). */
void __djinn_scope_wait(void* scope, int64_t milliseconds, void* coro)
{
    const int64_t added = add_timer(milliseconds < 0 ? INT64_MAX : __djinn_monotonic_precise_ms() + milliseconds + 1, scope, coro);
    DJINN_ASSERT(added == 0, "Out of memory");
}

void __djinn_scope_notify(void* scope)
{
    for (djinn_timer_t* timer = djinn_timers; timer; timer = timer->next)
    {
        if (timer->scope == scope) timer->deadline_ms = 0;
    }
}

void djinn_cancel_timers(void)
{
    for (djinn_timer_t* timer = djinn_timers; timer; timer = timer->next)
    {
        if (!timer->scope && djinn_coro_cancelled(timer->coro)) timer->deadline_ms = 0;
    }
}

/* Re-enqueues every due timer and returns how long (ms) the loop may sleep until the next one, or -1 if none. */
static int64_t djinn_fire_timers(void)
{
    if (!djinn_timers) return -1;
    const int64_t now = __djinn_monotonic_precise_ms();
    int64_t next = -1;
    djinn_timer_t** link = &djinn_timers;
    while (*link)
    {
        djinn_timer_t* timer = *link;
        if (timer->deadline_ms <= now)
        {
            *link = timer->next;
            djinn_enqueue_task(&djinn_rt.ready_queue, timer->coro);
            free(timer);
            continue;
        }
        if (timer->deadline_ms != INT64_MAX)
        {
            const int64_t remaining = timer->deadline_ms - now;
            if (next < 0 || remaining < next) next = remaining;
        }
        link = &timer->next;
    }
    return next;
}

/* Blocks until a task is queued (I/O threads signal the queue) or the timeout passes. */
static void djinn_wait_for_task(djinn_task_queue_t* q, int64_t milliseconds)
{
    if (milliseconds <= 0) return;
#ifdef _WIN32
    EnterCriticalSection(&q->mutex);
    if (q->count == 0) SleepConditionVariableCS(&q->cond, &q->mutex, (DWORD)milliseconds);
    LeaveCriticalSection(&q->mutex);
#else
    pthread_mutex_lock(&q->mutex);
    if (q->count == 0)
    {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += milliseconds / 1000;
        ts.tv_nsec += (milliseconds % 1000) * 1000000;
        if (ts.tv_nsec >= 1000000000)
        {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000;
        }
        pthread_cond_timedwait(&q->cond, &q->mutex, &ts);
    }
    pthread_mutex_unlock(&q->mutex);
#endif
}

static void process_completed_coro(void* handle, void* main_handle)
{
    djinn_remove_from_waiting(handle);
    void* parent = pop_continuation(handle);
    if (parent)
    {
        djinn_remove_from_waiting(parent);
        djinn_enqueue_task(&djinn_rt.ready_queue, parent);
    }
    else if (handle != main_handle)
    {
        __djinn_coro_destroy(handle);
    }
}

static void drain_ready_queue(void* main_handle)
{
    void* remaining;
    while ((remaining = djinn_dequeue_task(&djinn_rt.ready_queue)) != NULL)
    {
        if (!__djinn_coro_done(remaining))
        {
            resume_coro(remaining);
            if (!__djinn_coro_done(remaining))
            {
                if (!djinn_is_waiting(remaining))
                {
                    djinn_enqueue_task(&djinn_rt.ready_queue, remaining);
                }
                continue;
            }
        }
        process_completed_coro(remaining, main_handle);
    }
}

static void run_event_loop_core(void* main_handle)
{
    DJINN_ASSERT(main_handle, "main handle is NULL");

    inherit_context(main_handle);
    if (!djinn_is_in_waiting_set(main_handle))
    {
        djinn_enqueue_task(&djinn_rt.ready_queue, main_handle);
    }

    while (djinn_rt.running)
    {
        void* handle = djinn_dequeue_task(&djinn_rt.ready_queue);
        if (handle)
        {
            if (!__djinn_coro_done(handle))
            {
                resume_coro(handle);
                if (!__djinn_coro_done(handle))
                {
                    if (djinn_is_waiting(handle))
                    {
                        // Waiting for I/O or child — do NOT re-enqueue
                    }
                    else
                    {
                        // Cooperative yield — re-enqueue immediately
                        djinn_enqueue_task(&djinn_rt.ready_queue, handle);
                    }
                }
                else
                {
                    process_completed_coro(handle, main_handle);
                }
            }
            else
            {
                process_completed_coro(handle, main_handle);
            }
        }

        if (__djinn_coro_done(main_handle))
        {
            drain_ready_queue(main_handle);
            break;
        }

        const int64_t until_timer = djinn_fire_timers();
        if (djinn_rt.ready_queue.count == 0)
        {
            /* Nothing is runnable: every coroutine waits for I/O (the I/O threads signal the queue) or a timer. */
            djinn_wait_for_task(&djinn_rt.ready_queue, until_timer < 0 || until_timer > 20 ? 20 : until_timer);
        }
    }
}

int __djinn_event_loop(void* main_handle)
{
    run_event_loop_core(main_handle);

    void* promise = __djinn_coro_promise(main_handle, 4);
    const int result = *(int*)promise;
    __djinn_coro_destroy(main_handle);
    return result;
}

void __djinn_event_loop_run(void* main_handle)
{
    run_event_loop_core(main_handle);
}

/* ── Host-driven loop ──────────────────────────────────────────────────────────────────────────────────────────────
 * A host with a loop of its own (a window, an Android activity) does not block in the event loop: it calls
 * __djinn_loop_poll once per turn, on the same thread, so coroutines only ever run between two events or frames. */

static void (*djinn_host_waker)(void) = NULL;

void __djinn_loop_set_waker(void (*waker)(void))
{
    __atomic_store_n(&djinn_host_waker, waker, __ATOMIC_RELEASE);
}

/* A coroutine made ready by another thread: queue it and wake a host that sleeps on its own events. */
void djinn_post_ready(void* handle)
{
    djinn_enqueue_task(&djinn_rt.ready_queue, handle);
    void (*waker)(void) = __atomic_load_n(&djinn_host_waker, __ATOMIC_ACQUIRE);
    if (waker) waker();
}

static void step_coro(void* handle)
{
    if (!__djinn_coro_done(handle))
    {
        resume_coro(handle);
        if (!__djinn_coro_done(handle))
        {
            if (!djinn_is_waiting(handle)) djinn_enqueue_task(&djinn_rt.ready_queue, handle);
            return;
        }
    }
    process_completed_coro(handle, NULL);
}

static int32_t background_jobs = 0;

/* Runs ready coroutines for at most budget_ms (at least one) and fires due timers; never blocks. Returns how long the
 * host may sleep: 0 when work is ready, the milliseconds to the next timer, or -1 when nothing is scheduled here
 * (I/O and background work wake the host through the waker or __djinn_loop_wait). */
int64_t __djinn_loop_poll(int64_t budget_ms)
{
    if (!djinn_rt.running) return -1;
    djinn_fire_timers();
    const int64_t end = __djinn_monotonic_precise_ms() + budget_ms;
    void* handle;
    while ((handle = djinn_dequeue_task(&djinn_rt.ready_queue)) != NULL)
    {
        step_coro(handle);
        if (__djinn_monotonic_precise_ms() >= end) break;
    }
    const int64_t next = djinn_fire_timers();
    return djinn_rt.ready_queue.count > 0 ? 0 : next;
}

/* 1 while a coroutine is ready, waits (a timer, I/O, a child) or has work on a background thread. */
int32_t __djinn_loop_pending(void)
{
    if (!djinn_rt.running) return 0;
    return djinn_rt.ready_queue.count > 0 || coro_table_count > 0 || djinn_timers != NULL
        || __atomic_load_n(&background_jobs, __ATOMIC_ACQUIRE) > 0;
}

/* Sleeps up to milliseconds, less when a timer is due or another thread makes a coroutine ready. */
void __djinn_loop_wait(int64_t milliseconds)
{
    if (!djinn_rt.running)
    {
        __djinn_thread_sleep(milliseconds);
        return;
    }
    const int64_t next = djinn_fire_timers();
    if (next >= 0 && next < milliseconds) milliseconds = next;
    djinn_wait_for_task(&djinn_rt.ready_queue, milliseconds);
}

/* ── Background workers ────────────────────────────────────────────────────────────────────────────────────────────
 * Plain C functions run off the loop thread: CPU work a coroutine awaits (__djinn_background_run) and data-parallel
 * loops the caller joins (__djinn_parallel_for). Coroutines themselves never move to these threads. */

#define DJINN_MAX_BACKGROUND 8

typedef struct djinn_job
{
    void (*run)(void*);
    void* argument;
    void* coro;
    djinn_context_t* context;
    int64_t affinity;
    struct djinn_job* next;
} djinn_job_t;

typedef struct
{
    void (*body)(void*, int32_t);
    void* context;
    int32_t count;
    int32_t next;
    int32_t done;
    int32_t references;
} djinn_parallel_t;

static djinn_job_t* jobs_head = NULL;
static djinn_job_t* jobs_tail = NULL;
static int jobs_stop = 0;
static int worker_count = 0;
#ifdef _WIN32
static HANDLE workers[DJINN_MAX_BACKGROUND];
static CRITICAL_SECTION jobs_mutex;
static CONDITION_VARIABLE jobs_cond;
#define JOBS_LOCK() EnterCriticalSection(&jobs_mutex)
#define JOBS_UNLOCK() LeaveCriticalSection(&jobs_mutex)
#define JOBS_WAIT() SleepConditionVariableCS(&jobs_cond, &jobs_mutex, INFINITE)
#define JOBS_SIGNAL() WakeConditionVariable(&jobs_cond)
#define JOBS_BROADCAST() WakeAllConditionVariable(&jobs_cond)
#define DJINN_YIELD() SwitchToThread()
#else
static pthread_t workers[DJINN_MAX_BACKGROUND];
static pthread_mutex_t jobs_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t jobs_cond = PTHREAD_COND_INITIALIZER;
#define JOBS_LOCK() pthread_mutex_lock(&jobs_mutex)
#define JOBS_UNLOCK() pthread_mutex_unlock(&jobs_mutex)
#define JOBS_WAIT() pthread_cond_wait(&jobs_cond, &jobs_mutex)
#define JOBS_SIGNAL() pthread_cond_signal(&jobs_cond)
#define JOBS_BROADCAST() pthread_cond_broadcast(&jobs_cond)
#define DJINN_YIELD() sched_yield()
#endif

/* Work moved to another thread sees the task-local values of the task that asked for it; what it changes stays there. */
static void run_with_context(void (*run)(void*), void* argument, djinn_context_t* context)
{
    if (!context && !djinn_contexts_used())
    {
        run(argument);
        if (!djinn_contexts_used()) return;
    }
    else
    {
        djinn_context_release(djinn_context_swap(context));
        run(argument);
    }
    djinn_context_release(djinn_context_swap(NULL));
}

static DJINN_THREAD_FN(djinn_background_thread)
{
    (void)arg;
    djinn_affinity_follow_loop();
    for (;;)
    {
        JOBS_LOCK();
        while (!jobs_head && !jobs_stop) JOBS_WAIT();
        if (jobs_stop)
        {
            JOBS_UNLOCK();
            djinn_locals_thread_end();
            break;
        }
        djinn_job_t* job = jobs_head;
        jobs_head = job->next;
        if (!jobs_head) jobs_tail = NULL;
        JOBS_UNLOCK();
        djinn_affinity_apply(job->affinity);
        run_with_context(job->run, job->argument, job->context);
        if (job->coro)
        {
            djinn_post_ready(job->coro);
            __atomic_sub_fetch(&background_jobs, 1, __ATOMIC_ACQ_REL);
        }
        free(job);
    }
    return 0;
}

/* Called on the loop thread only. */
static int start_background_workers(void)
{
    if (worker_count > 0) return worker_count;
    int wanted = djinn_logical_cores() - 1;
    if (wanted < 1) wanted = 1;
    if (wanted > DJINN_MAX_BACKGROUND) wanted = DJINN_MAX_BACKGROUND;
#ifdef _WIN32
    InitializeCriticalSection(&jobs_mutex);
    InitializeConditionVariable(&jobs_cond);
#endif
    jobs_stop = 0;
    for (int i = 0; i < wanted; i++)
    {
#ifdef _WIN32
        workers[worker_count] = CreateThread(NULL, 0, djinn_background_thread, NULL, 0, NULL);
        if (workers[worker_count]) worker_count++;
#else
        if (pthread_create(&workers[worker_count], NULL, djinn_background_thread, NULL) == 0) worker_count++;
#endif
    }
    return worker_count;
}

static void stop_background_workers(void)
{
    if (worker_count == 0) return;
    JOBS_LOCK();
    jobs_stop = 1;
    JOBS_BROADCAST();
    JOBS_UNLOCK();
    for (int i = 0; i < worker_count; i++)
    {
#ifdef _WIN32
        WaitForSingleObject(workers[i], INFINITE);
        CloseHandle(workers[i]);
#else
        pthread_join(workers[i], NULL);
#endif
    }
    worker_count = 0;
    while (jobs_head)
    {
        djinn_job_t* next = jobs_head->next;
        djinn_context_release(jobs_head->context);
        free(jobs_head);
        jobs_head = next;
    }
    jobs_tail = NULL;
    background_jobs = 0;
#ifdef _WIN32
    DeleteCriticalSection(&jobs_mutex);
#endif
}

static void push_job(void (*run)(void*), void* argument, void* coro, int urgent)
{
    djinn_job_t* job = (djinn_job_t*)malloc(sizeof(djinn_job_t));
    DJINN_ASSERT(job, "Out of memory");
    job->run = run;
    job->argument = argument;
    job->coro = coro;
    job->context = djinn_context_current();
    job->affinity = djinn_affinity_for_work(coro == NULL);
    JOBS_LOCK();
    if (urgent)
    {
        job->next = jobs_head;
        jobs_head = job;
        if (!jobs_tail) jobs_tail = job;
    }
    else
    {
        job->next = NULL;
        if (jobs_tail) jobs_tail->next = job;
        else jobs_head = job;
        jobs_tail = job;
    }
    JOBS_SIGNAL();
    JOBS_UNLOCK();
}

/* run(argument) on a worker thread; the coroutine, which suspends right after, resumes on the loop thread when it
 * returns. Without a worker thread it runs here. */
void __djinn_background_run(void (*run)(void*), void* argument, void* coro)
{
    DJINN_ASSERT(run, "background function is NULL");
    DJINN_ASSERT(coro, "coro handle is NULL");
    __djinn_runtime_ensure();
    __djinn_mark_waiting(coro);
    if (start_background_workers() == 0)
    {
        run(argument);
        djinn_enqueue_task(&djinn_rt.ready_queue, coro);
        return;
    }
    __atomic_add_fetch(&background_jobs, 1, __ATOMIC_ACQ_REL);
    push_job(run, argument, coro, 0);
}

typedef struct
{
    void (*run)(void*);
    void* argument;
    void* coro;
    djinn_context_t* context;
    int64_t affinity;
} djinn_own_thread_t;

static DJINN_THREAD_FN(djinn_own_thread)
{
    djinn_own_thread_t job = *(djinn_own_thread_t*)arg;
    free(arg);
    djinn_affinity_follow_loop();
    djinn_affinity_apply(job.affinity);
    run_with_context(job.run, job.argument, job.context);
    djinn_locals_thread_end();
    djinn_post_ready(job.coro);
    __atomic_sub_fetch(&background_jobs, 1, __ATOMIC_ACQ_REL);
    return 0;
}

/* run(argument) on a thread of its own, for work that waits (a network request) and would starve the workers; the
 * coroutine, which suspends right after, resumes on the loop thread when it returns. Without a thread it runs here. */
void __djinn_thread_run(void (*run)(void*), void* argument, void* coro)
{
    DJINN_ASSERT(run, "thread function is NULL");
    DJINN_ASSERT(coro, "coro handle is NULL");
    __djinn_runtime_ensure();
    __djinn_mark_waiting(coro);
    djinn_own_thread_t* job = (djinn_own_thread_t*)malloc(sizeof(djinn_own_thread_t));
    DJINN_ASSERT(job, "Out of memory");
    job->run = run;
    job->argument = argument;
    job->coro = coro;
    job->context = djinn_context_current();
    job->affinity = djinn_affinity_for_work(0);
    __atomic_add_fetch(&background_jobs, 1, __ATOMIC_ACQ_REL);
#ifdef _WIN32
    HANDLE thread = CreateThread(NULL, 0, djinn_own_thread, job, 0, NULL);
    if (thread)
    {
        CloseHandle(thread);
        return;
    }
#else
    pthread_t thread;
    if (pthread_create(&thread, NULL, djinn_own_thread, job) == 0)
    {
        pthread_detach(thread);
        return;
    }
#endif
    djinn_context_release(job->context);
    free(job);
    __atomic_sub_fetch(&background_jobs, 1, __ATOMIC_ACQ_REL);
    run(argument);
    djinn_enqueue_task(&djinn_rt.ready_queue, coro);
}

int32_t __djinn_parallel_workers(void)
{
    __djinn_runtime_ensure();
    return start_background_workers() + 1;
}

/* Run by every thread of one parallel loop at once (the workers through parallel_helper, and the caller): each atomic
 * increment hands out an index no other thread gets. */
static void parallel_claim(djinn_parallel_t* work)
{
    for (;;)
    {
        const int32_t index = __atomic_fetch_add(&work->next, 1, __ATOMIC_ACQ_REL);
        if (index >= work->count) break;
        work->body(work->context, index);
        __atomic_add_fetch(&work->done, 1, __ATOMIC_ACQ_REL);
    }
}

static void parallel_release(djinn_parallel_t* work)
{
    if (__atomic_sub_fetch(&work->references, 1, __ATOMIC_ACQ_REL) == 0) free(work);
}

static void parallel_helper(void* argument)
{
    djinn_parallel_t* work = (djinn_parallel_t*)argument;
    parallel_claim(work);
    parallel_release(work);
}

/* body(context, i) for every i in [0, count), shared with the workers; returns when all are done. The caller takes
 * indices too, so a busy pool only makes the loop slower, never stuck. */
void __djinn_parallel_for(void (*body)(void*, int32_t), void* context, int32_t count)
{
    if (count <= 0) return;
    const int helpers = count > 1 ? __djinn_parallel_workers() - 1 : 0;
    if (helpers <= 0)
    {
        for (int32_t i = 0; i < count; i++) body(context, i);
        return;
    }
    djinn_parallel_t* work = (djinn_parallel_t*)malloc(sizeof(djinn_parallel_t));
    DJINN_ASSERT(work, "Out of memory");
    const int used = helpers < count - 1 ? helpers : count - 1;
    work->body = body;
    work->context = context;
    work->count = count;
    work->next = 0;
    work->done = 0;
    work->references = used + 1;
    for (int i = 0; i < used; i++) push_job(parallel_helper, work, NULL, 1);
    parallel_claim(work);
    while (__atomic_load_n(&work->done, __ATOMIC_ACQUIRE) < count) DJINN_YIELD();
    parallel_release(work);
}
