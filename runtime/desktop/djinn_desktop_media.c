// The media library of a desktop: the photos and videos in the user's Pictures and Videos folders, listed like the media
// store of a phone (libs/win32: WinMedia; the same code serves a Linux or macOS host). A page of a query has the layout of
// ui::MediaBackend (libs/ui/src/media/media.djinn).
//
// Roots: Pictures and Videos of the home folder (Movies too on macOS), or the folders of DJINN_MEDIA_DIRS (separated by ';'
// on Windows, ':' elsewhere) when it is set. Pictures: jpg, jpeg, png, webp, gif, bmp. Videos: mp4, m4v, mov, mkv, webm, avi, 3gp.

#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <io.h>
#include <fcntl.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define KIND_IMAGE 1
#define KIND_VIDEO 3
#define MAX_DEPTH 6

typedef struct
{
    char* path;
    char* name;
    char* bucket;
    int64_t bucket_id;
    int64_t id;
    int64_t size;
    int64_t taken_ms;
    int kind;
} entry;

static entry* entries = NULL;
static size_t entry_count = 0;
static size_t entry_capacity = 0;
static time_t scanned_at = 0;

static int64_t hash_text(const char* text)
{
    uint64_t h = 1469598103934665603ull;
    for (; *text; text++) h = (h ^ (uint8_t)*text) * 1099511628211ull;
    return (int64_t)(h >> 1);
}

static int extension_equals(const char* name, const char* list)
{
    const char* dot = strrchr(name, '.');
    if (dot == NULL) return 0;
    dot++;
    size_t length = strlen(dot);
    const char* at = list;
    while (*at)
    {
        const char* end = strchr(at, ',');
        size_t part = end ? (size_t)(end - at) : strlen(at);
        if (part == length)
        {
            size_t i = 0;
            for (; i < length; i++)
            {
                char a = dot[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
                if (a != at[i]) break;
            }
            if (i == length) return 1;
        }
        if (!end) break;
        at = end + 1;
    }
    return 0;
}

static int kind_of(const char* name)
{
    if (extension_equals(name, "jpg,jpeg,png,webp,gif,bmp")) return KIND_IMAGE;
    if (extension_equals(name, "mp4,m4v,mov,mkv,webm,avi,3gp")) return KIND_VIDEO;
    return 0;
}

static const char* mime_of(const char* name, int kind)
{
    if (extension_equals(name, "jpg,jpeg")) return "image/jpeg";
    if (extension_equals(name, "png")) return "image/png";
    if (extension_equals(name, "webp")) return "image/webp";
    if (extension_equals(name, "gif")) return "image/gif";
    if (extension_equals(name, "bmp")) return "image/bmp";
    if (extension_equals(name, "mp4,m4v")) return "video/mp4";
    if (extension_equals(name, "mov")) return "video/quicktime";
    if (extension_equals(name, "mkv")) return "video/x-matroska";
    if (extension_equals(name, "webm")) return "video/webm";
    return kind == KIND_VIDEO ? "video/*" : "image/*";
}

static void add_entry(const char* path, const char* name, const char* folder, int64_t size, int64_t taken_ms, int kind)
{
    if (entry_count == entry_capacity)
    {
        size_t capacity = entry_capacity ? entry_capacity * 2 : 256;
        entry* bigger = (entry*)realloc(entries, capacity * sizeof(entry));
        if (bigger == NULL) return;
        entries = bigger;
        entry_capacity = capacity;
    }
    const char* base = strrchr(folder, '/');
    const char* back = strrchr(folder, '\\');
    if (back != NULL && (base == NULL || back > base)) base = back;
    entry* e = &entries[entry_count++];
    e->path = strdup(path);
    e->name = strdup(name);
    e->bucket = strdup(base ? base + 1 : folder);
    e->bucket_id = hash_text(folder);
    e->id = hash_text(path);
    e->size = size;
    e->taken_ms = taken_ms;
    e->kind = kind;
}

static void clear_entries(void)
{
    for (size_t i = 0; i < entry_count; i++)
    {
        free(entries[i].path);
        free(entries[i].name);
        free(entries[i].bucket);
    }
    entry_count = 0;
}

#ifdef _WIN32
static char* narrow(const wchar_t* wide)
{
    int size = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (size <= 0) return NULL;
    char* text = (char*)malloc((size_t)size);
    if (text) WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, size, NULL, NULL);
    return text;
}

static wchar_t* widen(const char* text)
{
    int size = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    if (size <= 0) return NULL;
    wchar_t* wide = (wchar_t*)malloc((size_t)size * sizeof(wchar_t));
    if (wide) MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, size);
    return wide;
}
#endif

static void walk(const char* folder, int depth)
{
    if (depth > MAX_DEPTH) return;
#ifdef _WIN32
    char* pattern_text = (char*)malloc(strlen(folder) + 3);
    if (!pattern_text) return;
    sprintf(pattern_text, "%s\\*", folder);
    wchar_t* pattern = widen(pattern_text);
    free(pattern_text);
    if (!pattern) return;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(pattern, &data);
    free(pattern);
    if (find == INVALID_HANDLE_VALUE) return;
    do
    {
        if (data.cFileName[0] == L'.' && (data.cFileName[1] == 0 || (data.cFileName[1] == L'.' && data.cFileName[2] == 0))) continue;
        char* name = narrow(data.cFileName);
        if (!name) continue;
        char* path = (char*)malloc(strlen(folder) + strlen(name) + 2);
        if (path)
        {
            sprintf(path, "%s\\%s", folder, name);
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) walk(path, depth + 1);
            }
            else
            {
                int kind = kind_of(name);
                if (kind)
                {
                    uint64_t ticks = ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
                    int64_t ms = (int64_t)(ticks / 10000ull) - 11644473600000ll;
                    int64_t size = ((int64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
                    add_entry(path, name, folder, size, ms, kind);
                }
            }
            free(path);
        }
        free(name);
    } while (FindNextFileW(find, &data));
    FindClose(find);
#else
    DIR* dir = opendir(folder);
    if (!dir) return;
    struct dirent* item;
    while ((item = readdir(dir)) != NULL)
    {
        const char* name = item->d_name;
        if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0))) continue;
        char* path = (char*)malloc(strlen(folder) + strlen(name) + 2);
        if (!path) continue;
        sprintf(path, "%s/%s", folder, name);
        struct stat info;
        if (lstat(path, &info) == 0)
        {
            if (S_ISDIR(info.st_mode)) walk(path, depth + 1);
            else if (S_ISREG(info.st_mode))
            {
                int kind = kind_of(name);
                if (kind) add_entry(path, name, folder, (int64_t)info.st_size, (int64_t)info.st_mtime * 1000, kind);
            }
        }
        free(path);
    }
    closedir(dir);
#endif
}

static int compare(const void* left, const void* right)
{
    const entry* a = (const entry*)left;
    const entry* b = (const entry*)right;
    if (a->taken_ms != b->taken_ms) return (a->taken_ms < b->taken_ms) ? 1 : -1;
    return strcmp(a->path, b->path);
}

static void scan_roots(void)
{
    clear_entries();
    const char* custom = getenv("DJINN_MEDIA_DIRS");
    if (custom != NULL && custom[0] != 0)
    {
#ifdef _WIN32
        const char separator = ';';
#else
        const char separator = ':';
#endif
        char* copy = strdup(custom);
        char* at = copy;
        while (at && *at)
        {
            char* end = strchr(at, separator);
            if (end) *end = 0;
            if (*at) walk(at, 0);
            at = end ? end + 1 : NULL;
        }
        free(copy);
    }
    else
    {
#ifdef _WIN32
        const char* home = getenv("USERPROFILE");
        const char* sub = "\\";
        const char* names[] = { "Pictures", "Videos" };
#else
        const char* home = getenv("HOME");
        const char* sub = "/";
        const char* names[] = { "Pictures", "Videos", "Movies" };
#endif
        if (home != NULL)
        {
            for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
            {
                char* folder = (char*)malloc(strlen(home) + strlen(names[i]) + 2);
                if (!folder) continue;
                sprintf(folder, "%s%s%s", home, sub, names[i]);
                walk(folder, 0);
                free(folder);
            }
        }
    }
    if (entry_count > 1) qsort(entries, entry_count, sizeof(entry), compare);
    scanned_at = time(NULL);
}

// The listing is kept for 2 seconds: a gallery asks for the count and several pages in one frame.
static void refresh(void)
{
    if (scanned_at == 0 || time(NULL) - scanned_at >= 2) scan_roots();
}

// Forgets the listing: the next call looks at the disk again (after a delete or when the app knows the folders changed).
void djinn_desktop_media_rescan(void)
{
    scanned_at = 0;
}

static int wanted(const entry* e, int kinds, int64_t bucket)
{
    if (e->kind == KIND_IMAGE && !(kinds & 1)) return 0;
    if (e->kind == KIND_VIDEO && !(kinds & 2)) return 0;
    if (bucket != 0 && e->bucket_id != bucket) return 0;
    return 1;
}

int djinn_desktop_media_count(int kinds, int64_t bucket)
{
    refresh();
    int total = 0;
    for (size_t i = 0; i < entry_count; i++) if (wanted(&entries[i], kinds, bucket)) total++;
    return total;
}

typedef struct { uint8_t* data; size_t size; size_t capacity; } buffer;

static void put(buffer* b, const void* data, size_t size)
{
    if (b->size + size > b->capacity)
    {
        size_t capacity = b->capacity ? b->capacity : 1024;
        while (capacity < b->size + size) capacity *= 2;
        uint8_t* bigger = (uint8_t*)realloc(b->data, capacity);
        if (!bigger) return;
        b->data = bigger;
        b->capacity = capacity;
    }
    memcpy(b->data + b->size, data, size);
    b->size += size;
}

static void put32(buffer* b, int32_t value) { put(b, &value, 4); }
static void put64(buffer* b, int64_t value) { put(b, &value, 8); }
static void put_text(buffer* b, const char* text)
{
    int32_t length = (int32_t)strlen(text);
    put32(b, length);
    put(b, text, (size_t)length);
}

// One page of 'limit' items from 'offset'; the bytes belong to the caller (free with djinn_desktop_media_free).
uint8_t* djinn_desktop_media_query(int kinds, int offset, int limit, int64_t bucket, int newest, int* length)
{
    refresh();
    buffer page = { NULL, 0, 0 };
    put32(&page, 0);
    int32_t emitted = 0;
    int seen = 0;
    for (size_t step = 0; step < entry_count && emitted < limit; step++)
    {
        const entry* e = &entries[newest ? step : entry_count - 1 - step];
        if (!wanted(e, kinds, bucket)) continue;
        if (seen++ < offset) continue;
        put64(&page, e->id);
        put32(&page, e->kind);
        put64(&page, e->size);
        put32(&page, 0);
        put32(&page, 0);
        put64(&page, e->taken_ms);
        put64(&page, e->taken_ms / 1000);
        put64(&page, 0);
        put32(&page, 0);
        put64(&page, e->bucket_id);
        put_text(&page, mime_of(e->name, e->kind));
        put_text(&page, e->name);
        put_text(&page, e->bucket);
        put_text(&page, e->path);
        emitted++;
    }
    if (page.data == NULL) return NULL;
    memcpy(page.data, &emitted, 4);
    *length = (int)page.size;
    return page.data;
}

void djinn_desktop_media_free(uint8_t* page)
{
    free(page);
}

// A file descriptor for the file (-1 when it cannot be opened).
int djinn_desktop_media_open_fd(const char* path)
{
#ifdef _WIN32
    wchar_t* wide = widen(path);
    if (!wide) return -1;
    int fd = _wopen(wide, _O_RDONLY | _O_BINARY);
    free(wide);
    return fd;
#else
    return open(path, O_RDONLY);
#endif
}

// ---- the file dialog and the recycle bin (Windows) --------------------------------------------------------------------

static char* picked_text = NULL;

// Shows the system file dialog for photos and/or videos (kinds: 1, 2). Returns how many files were chosen (0: canceled); their
// paths, one per line, are in djinn_desktop_media_picked until the next call. Elsewhere it chooses nothing.
int djinn_desktop_media_pick(int kinds, int multiple)
{
    free(picked_text);
    picked_text = strdup("");
    int count = 0;
#ifdef _WIN32
    static wchar_t names[64 * 1024];
    names[0] = 0;
    wchar_t filter[256];
    size_t at = 0;
    const wchar_t* image_types = L"*.jpg;*.jpeg;*.png;*.webp;*.gif;*.bmp";
    const wchar_t* video_types = L"*.mp4;*.m4v;*.mov;*.mkv;*.webm;*.avi;*.3gp";
    const wchar_t* label = (kinds & 2) ? ((kinds & 1) ? L"Photos and videos" : L"Videos") : L"Photos";
    wcscpy(filter + at, label); at += wcslen(label) + 1;
    filter[at] = 0;
    if (kinds & 1) wcscat(filter + at, image_types);
    if ((kinds & 1) && (kinds & 2)) wcscat(filter + at, L";");
    if (kinds & 2) wcscat(filter + at, video_types);
    at += wcslen(filter + at) + 1;
    filter[at] = 0;
    OPENFILENAMEW dialog;
    memset(&dialog, 0, sizeof dialog);
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = names;
    dialog.nMaxFile = (DWORD)(sizeof names / sizeof names[0]);
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (multiple ? OFN_ALLOWMULTISELECT : 0);
    if (!GetOpenFileNameW(&dialog)) return 0;
    // one file: the full path; several: the folder, then each name, separated by NULs
    const wchar_t* first = names;
    size_t first_length = wcslen(first);
    buffer text = { NULL, 0, 0 };
    if (names[first_length + 1] == 0)
    {
        char* one = narrow(first);
        if (one) { put(&text, one, strlen(one)); free(one); count = 1; }
    }
    else
    {
        char* folder = narrow(first);
        const wchar_t* name = first + first_length + 1;
        while (folder && *name)
        {
            char* file = narrow(name);
            if (file)
            {
                if (count > 0) put(&text, "\n", 1);
                put(&text, folder, strlen(folder));
                put(&text, "\\", 1);
                put(&text, file, strlen(file));
                free(file);
                count++;
            }
            name += wcslen(name) + 1;
        }
        free(folder);
    }
    put(&text, "", 1);
    if (text.data) { free(picked_text); picked_text = (char*)text.data; }
#else
    (void)kinds;
    (void)multiple;
#endif
    return count;
}

const char* djinn_desktop_media_picked(void)
{
    return picked_text ? picked_text : "";
}

// Moves the files (paths, one per line) to the recycle bin with the system's confirmation. Returns 1 when they were deleted, 0 when the
// user canceled or it is not possible here.
int djinn_desktop_media_delete(const char* paths)
{
#ifdef _WIN32
    size_t length = strlen(paths);
    wchar_t* wide = widen(paths);
    if (!wide) return 0;
    // the shell wants the names separated by NULs and ended by two
    wchar_t* list = (wchar_t*)calloc(wcslen(wide) + 2, sizeof(wchar_t));
    if (!list) { free(wide); return 0; }
    wcscpy(list, wide);
    for (wchar_t* c = list; *c; c++) if (*c == L'\n') *c = 0;
    SHFILEOPSTRUCTW operation;
    memset(&operation, 0, sizeof operation);
    operation.hwnd = GetActiveWindow();
    operation.wFunc = FO_DELETE;
    operation.pFrom = list;
    operation.fFlags = FOF_ALLOWUNDO;
    int failed = SHFileOperationW(&operation);
    int done = failed == 0 && !operation.fAnyOperationsAborted;
    free(list);
    free(wide);
    (void)length;
    if (done) djinn_desktop_media_rescan();
    return done;
#else
    (void)paths;
    return 0;
#endif
}
