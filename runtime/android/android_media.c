// The media store for Djinn programs on Android (libs/android: Media): the C side of dev.djinn.DjinnMedia. Every function can
// be called from any thread: the Java calls are made on a thread attached to the VM, and what the system answers later (the
// permission dialog, the delete confirmation, a change of the media) is queued here for the app thread to collect with
// djinn_media_next_event. Also the opener of the image loader for "content://" and "djinn-thumb:" sources.
#include <android/log.h>
#include <jni.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "djinn_image.h"

extern jobject djinn_android_activity(void);
extern JavaVM* djinn_android_vm(void);
extern void djinn_android_wake(void);

#define MAX_BYTES ((size_t)256 * 1024 * 1024)

static __thread JNIEnv* media_env = NULL;
static pthread_mutex_t media_lock = PTHREAD_MUTEX_INITIALIZER;
static jclass media_class_ref = NULL;

static JNIEnv* env(void)
{
    if (media_env == NULL)
    {
        JavaVM* vm = djinn_android_vm();
        if (vm == NULL || (*vm)->AttachCurrentThread(vm, &media_env, NULL) != JNI_OK) media_env = NULL;
    }
    return media_env;
}

static int failed(JNIEnv* e)
{
    if (!(*e)->ExceptionCheck(e)) return 0;
    (*e)->ExceptionDescribe(e);
    (*e)->ExceptionClear(e);
    return 1;
}

// DjinnMedia is an app class: a thread attached from native code only sees the system's, so it comes from the activity's loader.
static jclass media_class(JNIEnv* e)
{
    pthread_mutex_lock(&media_lock);
    jclass found = media_class_ref;
    if (found == NULL)
    {
        jobject activity = djinn_android_activity();
        if (activity != NULL)
        {
            jclass activity_class = (*e)->GetObjectClass(e, activity);
            jmethodID get_loader = (*e)->GetMethodID(e, activity_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
            jobject loader = get_loader ? (*e)->CallObjectMethod(e, activity, get_loader) : NULL;
            if (loader != NULL)
            {
                jclass loader_class = (*e)->GetObjectClass(e, loader);
                jmethodID load = (*e)->GetMethodID(e, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
                jstring name = (*e)->NewStringUTF(e, "dev.djinn.DjinnMedia");
                jobject type = load ? (*e)->CallObjectMethod(e, loader, load, name) : NULL;
                if (!failed(e) && type != NULL) found = media_class_ref = (jclass)(*e)->NewGlobalRef(e, type);
                (*e)->DeleteLocalRef(e, name);
                (*e)->DeleteLocalRef(e, loader_class);
                (*e)->DeleteLocalRef(e, loader);
            }
            failed(e);
            (*e)->DeleteLocalRef(e, activity_class);
        }
    }
    pthread_mutex_unlock(&media_lock);
    return found;
}

static jmethodID method(JNIEnv* e, jclass type, const char* name, const char* signature)
{
    jmethodID id = (*e)->GetStaticMethodID(e, type, name, signature);
    failed(e);
    return id;
}

// ---- events ---------------------------------------------------------------------------------------------------------

#define EVENT_CAPACITY 64
typedef struct { int kind; int a; int b; } media_event;
static media_event events[EVENT_CAPACITY];
static int event_head = 0, event_tail = 0;

static void post(int kind, int a, int b)
{
    pthread_mutex_lock(&media_lock);
    int next = (event_head + 1) % EVENT_CAPACITY;
    if (next != event_tail)
    {
        events[event_head].kind = kind;
        events[event_head].a = a;
        events[event_head].b = b;
        event_head = next;
    }
    else if (kind == 2)
    {
        // a change that cannot be queued is not lost: the last queued event stays and the app reloads anyway
    }
    pthread_mutex_unlock(&media_lock);
    djinn_android_wake();
}

// The oldest event, or 0 when none. kind 1: the permissions are now 'a' (a mask); 2: the media changed; 3: the request 'a'
// (the id the app gave) ended with result 'b' (-1 ok, 0 canceled: Activity.RESULT_OK is -1).
int djinn_media_next_event(int* kind, int* a, int* b)
{
    int found = 0;
    pthread_mutex_lock(&media_lock);
    if (event_head != event_tail)
    {
        *kind = events[event_tail].kind;
        *a = events[event_tail].a;
        *b = events[event_tail].b;
        event_tail = (event_tail + 1) % EVENT_CAPACITY;
        found = 1;
    }
    pthread_mutex_unlock(&media_lock);
    return found;
}

JNIEXPORT void JNICALL Java_dev_djinn_DjinnMedia_nativeMediaChanged(JNIEnv* e, jclass type)
{
    (void)e;
    (void)type;
    post(2, 0, 0);
}

JNIEXPORT void JNICALL Java_dev_djinn_DjinnMedia_nativePermissionResult(JNIEnv* e, jclass type, jint granted)
{
    (void)e;
    (void)type;
    post(1, (int)granted, 0);
}

JNIEXPORT void JNICALL Java_dev_djinn_DjinnMedia_nativeRequestResult(JNIEnv* e, jclass type, jint request, jint result)
{
    (void)e;
    (void)type;
    post(3, (int)request, (int)result);
}

// The uris of the last pick (newline separated), kept until the next one.
static char* picked_text = NULL;

JNIEXPORT void JNICALL Java_dev_djinn_DjinnMedia_nativePicked(JNIEnv* e, jclass type, jint request, jstring uris)
{
    (void)type;
    const char* chars = uris ? (*e)->GetStringUTFChars(e, uris, NULL) : NULL;
    int count = 0;
    pthread_mutex_lock(&media_lock);
    free(picked_text);
    picked_text = chars ? strdup(chars) : strdup("");
    if (picked_text != NULL && picked_text[0] != 0)
    {
        count = 1;
        for (const char* c = picked_text; *c; c++) if (*c == '\n') count++;
    }
    pthread_mutex_unlock(&media_lock);
    if (chars) (*e)->ReleaseStringUTFChars(e, uris, chars);
    post(4, (int)request, count);
}

// ---- calls ----------------------------------------------------------------------------------------------------------

// The media permissions the app holds: 1 images, 2 video, 4 locations of the media.
int djinn_media_permissions(void)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return 0;
    jmethodID call = method(e, type, "permissions", "(Landroid/app/Activity;)I");
    if (!call) return 0;
    jint mask = (*e)->CallStaticIntMethod(e, type, call, activity);
    return failed(e) ? 0 : (int)mask;
}

// Shows the system permission dialog; the answer is an event of kind 1.
void djinn_media_request_permissions(int mask)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return;
    jmethodID call = method(e, type, "requestPermissions", "(Landroid/app/Activity;I)V");
    if (call) (*e)->CallStaticVoidMethod(e, type, call, activity, (jint)mask);
    failed(e);
}

int djinn_media_count(int kinds, int64_t bucket)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return 0;
    jmethodID call = method(e, type, "count", "(Landroid/app/Activity;IJ)I");
    if (!call) return 0;
    jint count = (*e)->CallStaticIntMethod(e, type, call, activity, (jint)kinds, (jlong)bucket);
    return failed(e) ? 0 : (int)count;
}

static uint8_t* copy_out(JNIEnv* e, jbyteArray array, size_t* size)
{
    if (array == NULL) return NULL;
    jsize length = (*e)->GetArrayLength(e, array);
    uint8_t* data = (length > 0 && (size_t)length <= MAX_BYTES) ? (uint8_t*)malloc((size_t)length) : NULL;
    if (data != NULL) (*e)->GetByteArrayRegion(e, array, 0, length, (jbyte*)data);
    (*e)->DeleteLocalRef(e, array);
    if (data == NULL) return NULL;
    *size = (size_t)length;
    return data;
}

void djinn_media_free(uint8_t* data)
{
    free(data);
}

// One page of items as the bytes DjinnMedia.query documents (free with djinn_media_free), NULL on failure.
uint8_t* djinn_media_query(int kinds, int offset, int limit, int64_t bucket, int newest, int* length)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return NULL;
    jmethodID call = method(e, type, "query", "(Landroid/app/Activity;IIIJZ)[B");
    if (!call) return NULL;
    jbyteArray array = (jbyteArray)(*e)->CallStaticObjectMethod(e, type, call, activity, (jint)kinds, (jint)offset, (jint)limit,
        (jlong)bucket, (jboolean)(newest ? 1 : 0));
    if (failed(e)) return NULL;
    size_t size = 0;
    uint8_t* data = copy_out(e, array, &size);
    *length = (int)size;
    return data;
}

static uint8_t* thumbnail(const char* uri, int width, int height, size_t* size)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return NULL;
    jmethodID call = method(e, type, "thumbnail", "(Landroid/app/Activity;Ljava/lang/String;II)[B");
    if (!call) return NULL;
    jstring link = (*e)->NewStringUTF(e, uri);
    jbyteArray array = (jbyteArray)(*e)->CallStaticObjectMethod(e, type, call, activity, link, (jint)width, (jint)height);
    (*e)->DeleteLocalRef(e, link);
    if (failed(e)) return NULL;
    return copy_out(e, array, size);
}

// A file descriptor for the content of a uri that the caller closes, or -1.
int djinn_media_open_fd(const char* uri)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return -1;
    jmethodID call = method(e, type, "openFd", "(Landroid/app/Activity;Ljava/lang/String;)I");
    if (!call) return -1;
    jstring link = (*e)->NewStringUTF(e, uri);
    jint fd = (*e)->CallStaticIntMethod(e, type, call, activity, link);
    (*e)->DeleteLocalRef(e, link);
    return failed(e) ? -1 : (int)fd;
}

// The whole content of a uri (malloc'd, free with djinn_media_free), NULL when it cannot be read.
uint8_t* djinn_media_read(const char* uri, size_t* size)
{
    int fd = djinn_media_open_fd(uri);
    if (fd < 0) return NULL;
    size_t capacity = 1 << 20, used = 0;
    uint8_t* data = (uint8_t*)malloc(capacity);
    while (data != NULL)
    {
        if (used == capacity)
        {
            if (capacity >= MAX_BYTES) { free(data); data = NULL; break; }
            uint8_t* bigger = (uint8_t*)realloc(data, capacity * 2);
            if (bigger == NULL) { free(data); data = NULL; break; }
            data = bigger;
            capacity *= 2;
        }
        ssize_t got = read(fd, data + used, capacity - used);
        if (got < 0) { free(data); data = NULL; break; }
        if (got == 0) break;
        used += (size_t)got;
    }
    close(fd);
    if (data != NULL && used == 0) { free(data); data = NULL; }
    *size = used;
    return data;
}

void djinn_media_observe(int on)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return;
    jmethodID call = method(e, type, "observe", "(Landroid/app/Activity;Z)V");
    if (call) (*e)->CallStaticVoidMethod(e, type, call, activity, (jboolean)(on ? 1 : 0));
    failed(e);
}

// Asks the system to delete the items (uris, one per line) after the user agreed; the outcome is an event of kind 3 with 'request'.
void djinn_media_delete(const char* uris, int request)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return;
    jmethodID call = method(e, type, "requestDelete", "(Landroid/app/Activity;Ljava/lang/String;I)V");
    if (!call) return;
    jstring list = (*e)->NewStringUTF(e, uris);
    (*e)->CallStaticVoidMethod(e, type, call, activity, list, (jint)request);
    (*e)->DeleteLocalRef(e, list);
    failed(e);
}

// Opens the system share sheet for the items (uris, one per line) of the mime type.
void djinn_media_share(const char* uris, const char* mime)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return;
    jmethodID call = method(e, type, "share", "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)V");
    if (!call) return;
    jstring list = (*e)->NewStringUTF(e, uris);
    jstring kind = (*e)->NewStringUTF(e, mime);
    (*e)->CallStaticVoidMethod(e, type, call, activity, list, kind);
    (*e)->DeleteLocalRef(e, list);
    (*e)->DeleteLocalRef(e, kind);
    failed(e);
}

// Opens the system picker for photos and videos (kinds: 1 images, 2 video); the answer is an event of kind 4.
void djinn_media_pick(int kinds, int multiple, int request)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? media_class(e) : NULL;
    if (!type || !activity) return;
    jmethodID call = method(e, type, "pick", "(Landroid/app/Activity;IZI)V");
    if (!call) return;
    (*e)->CallStaticVoidMethod(e, type, call, activity, (jint)kinds, (jboolean)(multiple != 0), (jint)request);
    failed(e);
}

// The uris of the last pick, newline separated (valid until the next pick).
const char* djinn_media_picked(void)
{
    return picked_text ? picked_text : "";
}

// ---- video (dev.djinn.DjinnVideo) -------------------------------------------------------------------------------------
// Frames come from the player's thread as RGBA pixels; the newest one of each player is kept here until the app thread copies it.
// Events (queued like the media ones): 10 a new frame of player 'a', 11 it is ready, 12 it ended, 13 it failed.

#define VIDEO_SLOTS 32
typedef struct { int handle; uint8_t* pixels; size_t capacity; int width; int height; int serial; } video_slot;
static video_slot video_slots[VIDEO_SLOTS];
static pthread_mutex_t video_lock = PTHREAD_MUTEX_INITIALIZER;

static video_slot* video_slot_of(int handle, int create)
{
    video_slot* empty = NULL;
    for (int i = 0; i < VIDEO_SLOTS; i++)
    {
        if (video_slots[i].handle == handle) return &video_slots[i];
        if (video_slots[i].handle == 0 && empty == NULL) empty = &video_slots[i];
    }
    if (create && empty != NULL) { memset(empty, 0, sizeof *empty); empty->handle = handle; }
    return create ? empty : NULL;
}

JNIEXPORT void JNICALL Java_dev_djinn_DjinnVideo_nativeFrame(JNIEnv* e, jclass type, jint handle, jobject pixels, jint width, jint height)
{
    (void)type;
    uint8_t* from = (uint8_t*)(*e)->GetDirectBufferAddress(e, pixels);
    size_t size = (size_t)width * (size_t)height * 4;
    if (from == NULL || size == 0) return;
    pthread_mutex_lock(&video_lock);
    video_slot* slot = video_slot_of(handle, 1);
    if (slot != NULL)
    {
        if (slot->capacity < size)
        {
            uint8_t* bigger = (uint8_t*)realloc(slot->pixels, size);
            if (bigger != NULL) { slot->pixels = bigger; slot->capacity = size; }
        }
        if (slot->capacity >= size)
        {
            memcpy(slot->pixels, from, size);
            slot->width = width;
            slot->height = height;
            slot->serial++;
            if (slot->serial <= 0) slot->serial = 1;
        }
    }
    pthread_mutex_unlock(&video_lock);
    post(10, (int)handle, 0);
}

JNIEXPORT void JNICALL Java_dev_djinn_DjinnVideo_nativeEvent(JNIEnv* e, jclass type, jint handle, jint kind)
{
    (void)e;
    (void)type;
    post(10 + (int)kind, (int)handle, 0);
}

static jclass video_class(JNIEnv* e)
{
    // DjinnVideo comes from the activity's class loader like DjinnMedia
    static jclass cached = NULL;
    pthread_mutex_lock(&media_lock);
    jclass found = cached;
    if (found == NULL)
    {
        jobject activity = djinn_android_activity();
        if (activity != NULL)
        {
            jclass activity_class = (*e)->GetObjectClass(e, activity);
            jmethodID get_loader = (*e)->GetMethodID(e, activity_class, "getClassLoader", "()Ljava/lang/ClassLoader;");
            jobject loader = get_loader ? (*e)->CallObjectMethod(e, activity, get_loader) : NULL;
            if (loader != NULL)
            {
                jclass loader_class = (*e)->GetObjectClass(e, loader);
                jmethodID load = (*e)->GetMethodID(e, loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
                jstring name = (*e)->NewStringUTF(e, "dev.djinn.DjinnVideo");
                jobject type = load ? (*e)->CallObjectMethod(e, loader, load, name) : NULL;
                if (!failed(e) && type != NULL) found = cached = (jclass)(*e)->NewGlobalRef(e, type);
                (*e)->DeleteLocalRef(e, name);
                (*e)->DeleteLocalRef(e, loader_class);
                (*e)->DeleteLocalRef(e, loader);
            }
            failed(e);
            (*e)->DeleteLocalRef(e, activity_class);
        }
    }
    pthread_mutex_unlock(&media_lock);
    return found;
}

// Opens a player for a content:// uri, file:// uri or path; frames fit inside max_width x max_height. Returns its handle, 0 on failure.
int djinn_video_open(const char* source, int max_width, int max_height)
{
    JNIEnv* e = env();
    jobject activity = djinn_android_activity();
    jclass type = e ? video_class(e) : NULL;
    if (!type || !activity) return 0;
    jmethodID call = method(e, type, "open", "(Landroid/app/Activity;Ljava/lang/String;II)I");
    if (!call) return 0;
    jstring link = (*e)->NewStringUTF(e, source);
    jint handle = (*e)->CallStaticIntMethod(e, type, call, activity, link, (jint)max_width, (jint)max_height);
    (*e)->DeleteLocalRef(e, link);
    return failed(e) ? 0 : (int)handle;
}

static void video_call(const char* name, const char* signature, int handle, int value, int with_value)
{
    JNIEnv* e = env();
    jclass type = e ? video_class(e) : NULL;
    if (!type) return;
    jmethodID call = method(e, type, name, signature);
    if (!call) return;
    if (with_value) (*e)->CallStaticVoidMethod(e, type, call, (jint)handle, (jint)value);
    else (*e)->CallStaticVoidMethod(e, type, call, (jint)handle);
    failed(e);
}

static int video_query(const char* name, int handle)
{
    JNIEnv* e = env();
    jclass type = e ? video_class(e) : NULL;
    if (!type) return 0;
    jmethodID call = method(e, type, name, "(I)I");
    if (!call) return 0;
    jint value = (*e)->CallStaticIntMethod(e, type, call, (jint)handle);
    return failed(e) ? 0 : (int)value;
}

void djinn_video_close(int handle)
{
    video_call("close", "(I)V", handle, 0, 0);
    pthread_mutex_lock(&video_lock);
    video_slot* slot = video_slot_of(handle, 0);
    if (slot != NULL) { free(slot->pixels); memset(slot, 0, sizeof *slot); }
    pthread_mutex_unlock(&video_lock);
}

void djinn_video_play(int handle) { video_call("play", "(I)V", handle, 0, 0); }
void djinn_video_pause(int handle) { video_call("pause", "(I)V", handle, 0, 0); }
void djinn_video_seek(int handle, int position) { video_call("seek", "(II)V", handle, position, 1); }
void djinn_video_set_loop(int handle, int on) { video_call("setLoop", "(IZ)V", handle, on, 1); }
void djinn_video_set_volume(int handle, int volume) { video_call("setVolume", "(II)V", handle, volume, 1); }
int djinn_video_position(int handle) { return video_query("position", handle); }
int djinn_video_duration(int handle) { return video_query("duration", handle); }
int djinn_video_state(int handle) { return video_query("state", handle); }

// Copies the newest frame of a player into pixels (capacity bytes). Returns its serial number (0: no frame yet); when the caller
// already has that serial nothing is copied.
int djinn_video_frame(int handle, uint8_t* pixels, int capacity, int* width, int* height, int serial)
{
    int result = 0;
    pthread_mutex_lock(&video_lock);
    video_slot* slot = video_slot_of(handle, 0);
    if (slot != NULL && slot->serial != 0)
    {
        size_t size = (size_t)slot->width * (size_t)slot->height * 4;
        *width = slot->width;
        *height = slot->height;
        if (slot->serial == serial) result = serial;
        else if (size <= (size_t)capacity) { memcpy(pixels, slot->pixels, size); result = slot->serial; }
    }
    pthread_mutex_unlock(&video_lock);
    return result;
}

// ---- the image loader's source ----------------------------------------------------------------------------------------

static __thread char thumb_name[1200];

// The source name of a thumbnail of the item that fits size x size: what the ui library's Images takes as a path. Valid until
// the next call on this thread.
const char* djinn_media_thumb_source(const char* uri, int size)
{
    snprintf(thumb_name, sizeof thumb_name, "djinn-thumb:%d:%s", size, uri);
    return thumb_name;
}

static uint8_t* open_source(const char* path, size_t* size)
{
    if (strncmp(path, "djinn-thumb:", 12) == 0)
    {
        const char* rest = path + 12;
        int side = atoi(rest);
        const char* uri = strchr(rest, ':');
        if (uri == NULL || side <= 0) return NULL;
        return thumbnail(uri + 1, side, side, size);
    }
    return djinn_media_read(path, size);
}

// Called once by the program (libs/android) before the first picture is requested.
void djinn_media_install(void)
{
    djinn_image_set_opener(open_source);
}
