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
#include <unistd.h>
typedef pthread_mutex_t loader_lock;
typedef pthread_cond_t loader_cond;
#define LOCK_INIT(l) pthread_mutex_init(l, NULL)
#define LOCK(l) pthread_mutex_lock(l)
#define UNLOCK(l) pthread_mutex_unlock(l)
#define COND_INIT(c) pthread_cond_init(c, NULL)
#define COND_WAIT(c, l) pthread_cond_wait(c, l)
#define COND_SIGNAL(c) pthread_cond_signal(c)
#endif

#define FEWEST_WORKERS 2
#define MOST_WORKERS 4 // each holds a decoded picture while it works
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
    int placeholder;
    int cover;
    int slack;
    int anchor_x;
    int anchor_y;
    int region;
    float asked[4]; // the part of a region request: left, top, width, height
    float part[4];
    int cancelled;
    int probe;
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
static float polled_part[4] = { 0.0f, 0.0f, 1.0f, 1.0f }; // of the thread that polls
static int bound_width = 0;
static int bound_height = 0;

void djinn_image_set_opener(djinn_image_opener fn)
{
    opener = fn;
}

void djinn_image_polled_part(float* part)
{
    memcpy(part, polled_part, sizeof(polled_part));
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
        if (item->placeholder)
            item->pixels = djinn_image_placeholder(data, size, item->max_width, item->max_height, &item->width, &item->height);
        else if (item->cover)
            item->pixels = djinn_image_decode_cover(data, size, item->max_width, item->max_height, item->slack, item->anchor_x,
                item->anchor_y, item->bound_width, item->bound_height, &item->width, &item->height, item->part);
        else if (item->region)
            item->pixels = djinn_image_decode_region(data, size, item->max_width, item->max_height, item->asked[0], item->asked[1],
                item->asked[2], item->asked[3], item->bound_width, item->bound_height, &item->width, &item->height, item->part);
        else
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

// Half of the processors, so decoding leaves room for the thread that draws.
static int worker_count(void)
{
#ifdef _WIN32
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    long processors = (long)info.dwNumberOfProcessors;
#else
    long processors = sysconf(_SC_NPROCESSORS_ONLN);
#endif
    long count = processors / 2;
    if (count < FEWEST_WORKERS) return FEWEST_WORKERS;
    return count > MOST_WORKERS ? MOST_WORKERS : (int)count;
}

static void start(void)
{
    if (started) return;
    LOCK_INIT(&lock);
    COND_INIT(&wake);
    started = 1;
    int workers = worker_count();
    for (int i = 0; i < workers; i++) {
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
    if (item->placeholder) { // it is only worth something before the pictures that are waiting
        item->next = pending_head;
        pending_head = item;
        if (pending_tail == NULL) pending_tail = item;
    } else {
        append(&pending_head, &pending_tail, item);
    }
    UNLOCK(&lock);
    COND_SIGNAL(&wake);
    return ticket;
}

// Reads and decodes the file at path on a worker. max_width/max_height ask for a downscaled decode (0 for the stored size).
uint64_t djinn_image_request_file(const char* path, int max_width, int max_height)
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
    return enqueue(item);
}

uint64_t djinn_image_request_cover(const char* path, int width, int height, int slack, int anchor_x, int anchor_y)
{
    if (path == NULL || width <= 0 || height <= 0) return 0;
    job* item = (job*)calloc(1, sizeof(job));
    size_t length = strlen(path) + 1;
    char* copy = (char*)malloc(length);
    if (!item || !copy) { free(item); free(copy); return 0; }
    memcpy(copy, path, length);
    item->path = copy;
    item->max_width = width;
    item->max_height = height;
    item->cover = 1;
    item->slack = slack;
    item->anchor_x = anchor_x;
    item->anchor_y = anchor_y;
    return enqueue(item);
}

uint64_t djinn_image_request_region(const char* path, int width, int height, float left, float top, float part_width,
    float part_height)
{
    if (path == NULL || width <= 0 || height <= 0) return 0;
    job* item = (job*)calloc(1, sizeof(job));
    size_t length = strlen(path) + 1;
    char* copy = (char*)malloc(length);
    if (!item || !copy) { free(item); free(copy); return 0; }
    memcpy(copy, path, length);
    item->path = copy;
    item->max_width = width;
    item->max_height = height;
    item->region = 1;
    item->asked[0] = left;
    item->asked[1] = top;
    item->asked[2] = part_width;
    item->asked[3] = part_height;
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
uint64_t djinn_image_request_bytes(const uint8_t* data, size_t size, int max_width, int max_height)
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
    return enqueue(item);
}

#define MAX_PLACEHOLDER_URL ((size_t)64 * 1024)

static int base64_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// The bytes of a "data:image/...;base64,..." url (malloc'd), or NULL.
static uint8_t* data_url_bytes(const char* url, size_t length, size_t* size)
{
    if (length < 11 || length > MAX_PLACEHOLDER_URL || memcmp(url, "data:image/", 11) != 0) return NULL;
    const char* comma = (const char*)memchr(url, ',', length);
    if (comma == NULL || comma - url < 18 || memcmp(comma - 7, ";base64", 7) != 0) return NULL;
    const char* end = url + length;
    uint8_t* bytes = (uint8_t*)malloc((size_t)(end - comma) / 4 * 3 + 3);
    if (bytes == NULL) return NULL;
    size_t count = 0;
    uint32_t bits = 0;
    int held = 0;
    for (const char* at = comma + 1; at < end && *at != '='; at++) {
        if (*at == ' ' || *at == '\n' || *at == '\r' || *at == '\t') continue;
        int value = base64_value(*at);
        if (value < 0) { free(bytes); return NULL; }
        bits = ((bits << 6) | (uint32_t)value) & 0xFFFFFF;
        held += 6;
        if (held >= 8) {
            held -= 8;
            bytes[count++] = (uint8_t)(bits >> held);
        }
    }
    if (count == 0) { free(bytes); return NULL; }
    *size = count;
    return bytes;
}

uint64_t djinn_image_request_placeholder(const char* url, size_t length, int max_width, int max_height)
{
    if (url == NULL) return 0;
    size_t size = 0;
    uint8_t* bytes = data_url_bytes(url, length, &size);
    if (bytes == NULL) return 0;
    job* item = (job*)calloc(1, sizeof(job));
    if (item == NULL) { free(bytes); return 0; }
    item->bytes = bytes;
    item->size = size;
    item->max_width = max_width;
    item->max_height = max_height;
    item->placeholder = 1;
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
// not be read, 3 the data is not a picture this decoder reads. width/height are the decoded size, stored_width/stored_height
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
    if ((item->cover || item->region) && item->status == 1) {
        memcpy(polled_part, item->part, sizeof(polled_part));
    } else {
        polled_part[0] = polled_part[1] = 0.0f;
        polled_part[2] = polled_part[3] = 1.0f;
    }
    free(item->path);
    free(item->bytes);
    free(item);
    return ticket;
}
