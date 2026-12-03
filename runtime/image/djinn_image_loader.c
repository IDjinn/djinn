// Decodes pictures on worker threads so the UI thread never waits for a file read or a decode. The UI thread asks for a
// picture with djinn_image_request* (a ticket comes back at once), and collects the finished ones with djinn_image_poll
// between frames. Pixels are RGBA8, free them with djinn_image_free.
#define _CRT_SECURE_NO_WARNINGS
#include "djinn_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
typedef CRITICAL_SECTION loader_lock;
typedef CONDITION_VARIABLE loader_cond;
#define LOCK_INIT(l) InitializeCriticalSection(l)
#define LOCK(l) EnterCriticalSection(l)
#define UNLOCK(l) LeaveCriticalSection(l)
#define COND_INIT(c) InitializeConditionVariable(c)
#define COND_WAIT(c, l) SleepConditionVariableCS(c, l, INFINITE)
#define COND_SIGNAL(c) WakeConditionVariable(c)
#else
#include <pthread.h>
typedef pthread_mutex_t loader_lock;
typedef pthread_cond_t loader_cond;
#define LOCK_INIT(l) pthread_mutex_init(l, NULL)
#define LOCK(l) pthread_mutex_lock(l)
#define UNLOCK(l) pthread_mutex_unlock(l)
#define COND_INIT(c) pthread_cond_init(c, NULL)
#define COND_WAIT(c, l) pthread_cond_wait(c, l)
#define COND_SIGNAL(c) pthread_cond_signal(c)
#endif

#define WORKERS 2
#define MAX_FILE_BYTES ((size_t)256 * 1024 * 1024)

typedef struct job {
    uint64_t ticket;
    char* path;
    uint8_t* bytes;
    size_t size;
    int max_width;
    int max_height;
    int bound_width;
    int bound_height;
    int cancelled;
    int probe;
    int preview;
    int done;
    int status;
    int stored_width;
    int stored_height;
    int width;
    int height;
    uint8_t* pixels;
    struct job* next;
} job;

static loader_lock lock;
static loader_cond wake;
static int started = 0;
static uint64_t next_ticket = 1;
static job* pending_head = NULL;
static job* pending_tail = NULL;
static job* finished_head = NULL;
static job* finished_tail = NULL;

static void append(job** head, job** tail, job* item)
{
    item->next = NULL;
    if (*tail) (*tail)->next = item;
    else *head = item;
    *tail = item;
}

static djinn_image_opener opener = NULL;
static int bound_width = 0;
static int bound_height = 0;

void djinn_image_set_opener(djinn_image_opener fn)
{
    opener = fn;
}

void djinn_image_set_bounds(int width, int height)
{
    bound_width = width;
    bound_height = height;
}

static uint8_t* read_file(const char* path, size_t* size)
{
    if (opener && (strncmp(path, "content://", 10) == 0 || strncmp(path, "djinn-thumb:", 12) == 0))
        return opener(path, size);
    FILE* file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return NULL; }
    long length = ftell(file);
    if (length <= 0 || (size_t)length > MAX_FILE_BYTES || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return NULL; }
    uint8_t* data = (uint8_t*)malloc((size_t)length);
    if (data && fread(data, 1, (size_t)length, file) != (size_t)length) { free(data); data = NULL; }
    fclose(file);
    *size = (size_t)length;
    return data;
}

// Hands the UI thread a preview while the worker goes on with the picture (queued first, so it is also polled first).
static void publish_preview(const job* item, const uint8_t* data, size_t size)
{
    int width = 0, height = 0;
    uint8_t* pixels = djinn_image_preview(data, size, item->max_width, item->max_height, item->bound_width, item->bound_height,
        &width, &height);
    if (pixels == NULL) return;
    job* early = (job*)calloc(1, sizeof(job));
    if (early == NULL) { free(pixels); return; }
    early->ticket = item->ticket;
    early->status = 5;
    early->stored_width = item->stored_width;
    early->stored_height = item->stored_height;
    early->width = width;
    early->height = height;
    early->pixels = pixels;
    LOCK(&lock);
    append(&finished_head, &finished_tail, early);
    UNLOCK(&lock);
}

static void run(job* item)
{
    uint8_t* data = item->bytes;
    size_t size = item->size;
    if (data == NULL) data = read_file(item->path, &size);
    if (data == NULL) { item->status = 2; return; }
    int orientation = 1;
    int format = djinn_image_probe(data, size, &item->stored_width, &item->stored_height, &orientation);
    if (format != DJINN_IMAGE_UNKNOWN && orientation >= 5) {
        int t = item->stored_width;
        item->stored_width = item->stored_height;
        item->stored_height = t;
    }
    if (format == DJINN_IMAGE_UNKNOWN) {
        item->status = 3;
    } else if (item->probe) {
        item->status = 4;
    } else {
        if (item->preview) publish_preview(item, data, size);
        item->pixels = djinn_image_decode_within(data, size, item->max_width, item->max_height, item->bound_width,
            item->bound_height, &item->width, &item->height);
        item->status = item->pixels ? 1 : 3;
    }
    if (item->bytes == NULL) free(data);
}

#ifdef _WIN32
static DWORD WINAPI worker(LPVOID unused)
#else
static void* worker(void* unused)
#endif
{
    (void)unused;
    for (;;) {
        LOCK(&lock);
        while (pending_head == NULL) COND_WAIT(&wake, &lock);
        job* item = pending_head;
        pending_head = item->next;
        if (pending_head == NULL) pending_tail = NULL;
        int skip = item->cancelled;
        UNLOCK(&lock);
        if (!skip) run(item);
        LOCK(&lock);
        item->done = 1;
        append(&finished_head, &finished_tail, item);
        UNLOCK(&lock);
    }
    return 0;
}

static void start(void)
{
    if (started) return;
    LOCK_INIT(&lock);
    COND_INIT(&wake);
    started = 1;
    for (int i = 0; i < WORKERS; i++) {
#ifdef _WIN32
        HANDLE thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (thread) CloseHandle(thread);
#else
        pthread_t thread;
        if (pthread_create(&thread, NULL, worker, NULL) == 0) pthread_detach(thread);
#endif
    }
}

static uint64_t enqueue(job* item)
{
    if (!started) start();
    item->bound_width = bound_width;
    item->bound_height = bound_height;
    LOCK(&lock);
    item->ticket = next_ticket++;
    uint64_t ticket = item->ticket;
    append(&pending_head, &pending_tail, item);
    UNLOCK(&lock);
    COND_SIGNAL(&wake);
    return ticket;
}

// A box of 64 x 64 px or less decodes at once: a preview would only add work.
static int wants_preview(int preview, int max_width, int max_height)
{
    if (max_width < 0) max_width = -max_width;
    if (max_height < 0) max_height = -max_height;
    return preview && !(max_width > 0 && max_height > 0 && max_width <= 64 && max_height <= 64);
}

// Reads and decodes the file at path on a worker. max_width/max_height ask for a downscaled decode (0 for the stored size).
uint64_t djinn_image_request_file(const char* path, int max_width, int max_height, int preview)
{
    if (path == NULL) return 0;
    job* item = (job*)calloc(1, sizeof(job));
    size_t length = strlen(path) + 1;
    char* copy = (char*)malloc(length);
    if (!item || !copy) { free(item); free(copy); return 0; }
    memcpy(copy, path, length);
    item->path = copy;
    item->max_width = max_width;
    item->max_height = max_height;
    item->preview = wants_preview(preview, max_width, max_height);
    return enqueue(item);
}

// Reads only the size of the picture (as it is shown, after the EXIF orientation): status 4, no pixels.
uint64_t djinn_image_request_probe(const char* path)
{
    if (path == NULL) return 0;
    job* item = (job*)calloc(1, sizeof(job));
    size_t length = strlen(path) + 1;
    char* copy = (char*)malloc(length);
    if (!item || !copy) { free(item); free(copy); return 0; }
    memcpy(copy, path, length);
    item->path = copy;
    item->probe = 1;
    return enqueue(item);
}

// The same for bytes the caller already has (copied, the caller keeps its buffer).
uint64_t djinn_image_request_bytes(const uint8_t* data, size_t size, int max_width, int max_height, int preview)
{
    if (data == NULL || size == 0 || size > MAX_FILE_BYTES) return 0;
    job* item = (job*)calloc(1, sizeof(job));
    uint8_t* copy = (uint8_t*)malloc(size);
    if (!item || !copy) { free(item); free(copy); return 0; }
    memcpy(copy, data, size);
    item->bytes = copy;
    item->size = size;
    item->max_width = max_width;
    item->max_height = max_height;
    item->preview = wants_preview(preview, max_width, max_height);
    return enqueue(item);
}

// A request whose result is no longer wanted: it is skipped when still queued, and its pixels are dropped when it finishes.
void djinn_image_cancel(uint64_t ticket)
{
    if (!started) return;
    LOCK(&lock);
    for (job* item = pending_head; item; item = item->next)
        if (item->ticket == ticket) item->cancelled = 1;
    UNLOCK(&lock);
}

// Takes one finished request. Returns its ticket, or 0 when none is ready. status: 1 decoded (pixels set), 4 only the size was asked for, 2 the file could
// not be read, 3 the data is not a picture this decoder reads, 5 a preview (the ticket comes again). width/height are the decoded size, stored_width/stored_height
// the size of the picture itself.
uint64_t djinn_image_poll(int* status, int* width, int* height, int* stored_width, int* stored_height, uint8_t** pixels)
{
    if (!started) return 0;
    LOCK(&lock);
    job* item = finished_head;
    if (item) {
        finished_head = item->next;
        if (finished_head == NULL) finished_tail = NULL;
    }
    UNLOCK(&lock);
    if (!item) return 0;
    uint64_t ticket = item->ticket;
    *status = item->status;
    *width = item->width;
    *height = item->height;
    *stored_width = item->stored_width;
    *stored_height = item->stored_height;
    *pixels = item->pixels;
    free(item->path);
    free(item->bytes);
    free(item);
    return ticket;
}
