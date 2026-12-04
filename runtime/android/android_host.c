// The Android side of the UI host: the native_app_glue entry (android_main), the looper, the window, touch events,
// the software present and the fonts (stb_truetype over the system fonts). libs/android binds these functions.
// Built only by tools/build_runtime.sh --android, together with the NDK's android_native_app_glue.c.
#include <android/configuration.h>
#include <android/input.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <jni.h>
#include <pthread.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb/stb_truetype.h"

extern int main(int argc, char** argv);

// per app thread: the activity can be recreated while the previous app thread is still winding down
static __thread struct android_app* djinn_app = NULL;
static __thread int djinn_window_ready = 0;
static __thread int djinn_dirty = 0;
static __thread int djinn_save = 0;

#define TOUCH_CAPACITY 64
typedef struct { float x, y, x2, y2; int action, fingers; } djinn_touch_t;
static __thread djinn_touch_t djinn_touches[TOUCH_CAPACITY];
static __thread int djinn_touch_head = 0, djinn_touch_tail = 0;

// Text and keys that come from the Java side (the soft keyboard's InputConnection, on the UI thread) and the window insets
// the Java side reports. Shared between threads, so guarded; the app thread's looper is woken when something arrives.
#define INJECT_CAPACITY 256
typedef struct { int text; int value; int meta; } djinn_injected_t;
static djinn_injected_t djinn_injected[INJECT_CAPACITY];
static int djinn_inject_head = 0, djinn_inject_tail = 0;
static pthread_mutex_t djinn_inject_lock = PTHREAD_MUTEX_INITIALIZER;
static ALooper* djinn_looper = NULL;
static int djinn_java_insets[4] = {0, 0, 0, 0};
static int djinn_java_insets_set = 0;

static void inject(int text, int value, int meta)
{
    pthread_mutex_lock(&djinn_inject_lock);
    int next = (djinn_inject_head + 1) % INJECT_CAPACITY;
    if (next != djinn_inject_tail)
    {
        djinn_injected[djinn_inject_head].text = text;
        djinn_injected[djinn_inject_head].value = value;
        djinn_injected[djinn_inject_head].meta = meta;
        djinn_inject_head = next;
    }
    pthread_mutex_unlock(&djinn_inject_lock);
    if (djinn_looper != NULL) ALooper_wake(djinn_looper);
}

// dev.djinn.DjinnActivity.nativeText: text the keyboard committed (UTF-16), as code points
JNIEXPORT void JNICALL Java_dev_djinn_DjinnActivity_nativeText(JNIEnv* e, jclass type, jstring text)
{
    (void)type;
    if (text == NULL) return;
    jsize length = (*e)->GetStringLength(e, text);
    const jchar* units = (*e)->GetStringChars(e, text, NULL);
    if (units == NULL) return;
    for (jsize i = 0; i < length; i++)
    {
        int c = units[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < length && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000)
        {
            c = 0x10000 + ((c - 0xD800) << 10) + (units[i + 1] - 0xDC00);
            i++;
        }
        inject(1, c, 0);
    }
    (*e)->ReleaseStringChars(e, text, units);
}

// dev.djinn.DjinnActivity.nativeKey: a key press from the keyboard (backspace, enter, arrows)
JNIEXPORT void JNICALL Java_dev_djinn_DjinnActivity_nativeKey(JNIEnv* e, jclass type, jint code, jint meta)
{
    (void)e;
    (void)type;
    inject(0, code, meta);
}

// The app drew its first frame: the activity keeps the system splash screen (and the window background) until then.
static volatile int djinn_first_frame = 0;

void djinn_android_ready(void)
{
    djinn_first_frame = 1;
}

// dev.djinn.DjinnActivity.nativeReady
JNIEXPORT jboolean JNICALL Java_dev_djinn_DjinnActivity_nativeReady(JNIEnv* e, jclass type)
{
    (void)e;
    (void)type;
    return djinn_first_frame ? JNI_TRUE : JNI_FALSE;
}

// dev.djinn.DjinnActivity.nativeInsets: the window insets in pixels
JNIEXPORT void JNICALL Java_dev_djinn_DjinnActivity_nativeInsets(JNIEnv* e, jclass type, jint left, jint top, jint right, jint bottom)
{
    (void)e;
    (void)type;
    pthread_mutex_lock(&djinn_inject_lock);
    djinn_java_insets[0] = left;
    djinn_java_insets[1] = top;
    djinn_java_insets[2] = right;
    djinn_java_insets[3] = bottom;
    djinn_java_insets_set = 1;
    pthread_mutex_unlock(&djinn_inject_lock);
    __android_log_print(ANDROID_LOG_INFO, "djinn", "window insets: left %d top %d right %d bottom %d", (int)left, (int)top, (int)right, (int)bottom);
    if (djinn_looper != NULL) ALooper_wake(djinn_looper);
}

#define KEY_CAPACITY 64
typedef struct { int code; int meta; int action; } djinn_key_t;
static __thread djinn_key_t djinn_keys[KEY_CAPACITY];
static __thread int djinn_key_head = 0, djinn_key_tail = 0;

void djinn_android_log(const char* text)
{
    __android_log_write(ANDROID_LOG_INFO, "djinn", text);
}

// printf and stderr go nowhere on Android: a thread reads them from a pipe and writes each line to logcat (tag "djinn").
static void* pump_stdio(void* arg)
{
    int fd = (int)(intptr_t)arg;
    char line[1024];
    size_t used = 0;
    char byte;
    while (read(fd, &byte, 1) > 0)
    {
        if (byte == '\n' || used == sizeof line - 1)
        {
            line[used] = 0;
            if (used > 0) __android_log_write(ANDROID_LOG_INFO, "djinn", line);
            used = 0;
        }
        else line[used++] = byte;
    }
    return NULL;
}

static void redirect_stdio(void)
{
    int fds[2];
    if (pipe(fds) != 0) return;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    dup2(fds[1], 1);
    dup2(fds[1], 2);
    pthread_t thread;
    if (pthread_create(&thread, NULL, pump_stdio, (void*)(intptr_t)fds[0]) == 0) pthread_detach(thread);
}

static void on_command(struct android_app* app, int32_t command)
{
    switch (command)
    {
    case APP_CMD_INIT_WINDOW:
        djinn_window_ready = app->window != NULL;
        djinn_dirty = 1;
        break;
    case APP_CMD_TERM_WINDOW:
        djinn_window_ready = 0;
        break;
    case APP_CMD_PAUSE:
    case APP_CMD_SAVE_STATE:
    case APP_CMD_STOP:
        djinn_save = 1;
        break;
    case APP_CMD_WINDOW_RESIZED:
    case APP_CMD_WINDOW_REDRAW_NEEDED:
    case APP_CMD_CONFIG_CHANGED:
    case APP_CMD_CONTENT_RECT_CHANGED:
    case APP_CMD_GAINED_FOCUS:
        djinn_dirty = 1;
        break;
    default:
        break;
    }
}

static int32_t on_input(struct android_app* app, AInputEvent* event)
{
    (void)app;
    if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY)
    {
        int code = AKeyEvent_getKeyCode(event);
        // Back and the volume keys stay with the system
        if (code == AKEYCODE_BACK || code == AKEYCODE_VOLUME_UP || code == AKEYCODE_VOLUME_DOWN || code == AKEYCODE_POWER) return 0;
        int next_key = (djinn_key_head + 1) % KEY_CAPACITY;
        if (next_key == djinn_key_tail) return 1;
        djinn_keys[djinn_key_head].code = code;
        djinn_keys[djinn_key_head].meta = AKeyEvent_getMetaState(event);
        djinn_keys[djinn_key_head].action = AKeyEvent_getAction(event);
        djinn_key_head = next_key;
        return 1;
    }
    if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION) return 0;
    int next = (djinn_touch_head + 1) % TOUCH_CAPACITY;
    if (next == djinn_touch_tail) return 1;
    int32_t full = AMotionEvent_getAction(event);
    int action = full & AMOTION_EVENT_ACTION_MASK;
    // a second finger that comes or goes is a move with two fingers or with the ones that stay
    size_t leaving = (size_t)-1;
    if (action == AMOTION_EVENT_ACTION_POINTER_UP)
        leaving = (size_t)((full & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
    if (action == AMOTION_EVENT_ACTION_POINTER_DOWN || action == AMOTION_EVENT_ACTION_POINTER_UP) action = AMOTION_EVENT_ACTION_MOVE;
    djinn_touch_t touch = { 0.0f, 0.0f, 0.0f, 0.0f, action, 0 };
    size_t count = AMotionEvent_getPointerCount(event);
    for (size_t i = 0; i < count && touch.fingers < 2; i++) {
        if (i == leaving) continue;
        if (touch.fingers == 0) {
            touch.x = AMotionEvent_getX(event, i);
            touch.y = AMotionEvent_getY(event, i);
        } else {
            touch.x2 = AMotionEvent_getX(event, i);
            touch.y2 = AMotionEvent_getY(event, i);
        }
        touch.fingers++;
    }
    djinn_touches[djinn_touch_head] = touch;
    djinn_touch_head = next;
    return 1;
}

// The glue runs this on its own thread: it starts the Djinn program, whose main runs the UI host loop.
// One Djinn program per process: its globals (the UI block lists, the signals) are not thread safe. Starting the launcher
// again while the app runs creates a second activity, whose glue thread lands here; that one is finished and returns.
static atomic_int djinn_main_running = 0;

// What other threads need to call into Java (the media store shim, the image workers): the activity and the VM.
static jobject djinn_process_activity = NULL;
static JavaVM* djinn_process_vm = NULL;

jobject djinn_android_activity(void) { return djinn_process_activity; }
JavaVM* djinn_android_vm(void) { return djinn_process_vm; }

extern void __djinn_loop_set_waker(void (*waker)(void));

// Wakes the app thread's looper (a reply from the system arrived on another thread).
void djinn_android_wake(void) { if (djinn_looper != NULL) ALooper_wake(djinn_looper); }

void android_main(struct android_app* app)
{
    if (atomic_exchange(&djinn_main_running, 1) != 0)
    {
        djinn_android_log("android_main: the program is already running, ignoring the second entry");
        ANativeActivity_finish(app->activity);
        return;
    }
    djinn_app = app;
    djinn_process_activity = app->activity->clazz;
    djinn_process_vm = app->activity->vm;
    djinn_looper = ALooper_forThread();
    __djinn_loop_set_waker(djinn_android_wake);
    redirect_stdio();
    app->onAppCmd = on_command;
    app->onInputEvent = on_input;
    djinn_android_log("android_main: starting the Djinn program");
    main(0, NULL);
    ANativeActivity_finish(app->activity);
    atomic_store(&djinn_main_running, 0);
}

// Waits up to timeout_ms (-1: until something happens) for events. Returns -1 when the activity is being destroyed,
// otherwise 1 when the window is ready and 0 when there is none; djinn_android_take_dirty tells if a redraw is due.
int djinn_android_pump(int timeout_ms)
{
    if (djinn_app == NULL) return -1;
    int events;
    struct android_poll_source* source;
    int wait = timeout_ms;
    while (ALooper_pollOnce(wait, NULL, &events, (void**)&source) >= 0)
    {
        if (source != NULL) source->process(djinn_app, source);
        if (djinn_app->destroyRequested) return -1;
        wait = 0;
    }
    if (djinn_app->destroyRequested) return -1;
    return djinn_window_ready;
}

// 1 once after the activity was paused, stopped or asked to save its state: the system may kill the process from
// then on without notice, so what the app keeps (Storage) has to be written now.
int djinn_android_take_save(void)
{
    int save = djinn_save;
    djinn_save = 0;
    return save;
}

// The app's private files folder (Context.getFilesDir()); no other app can read it.
const char* djinn_android_files_dir(void)
{
    if (djinn_app == NULL || djinn_app->activity == NULL) return NULL;
    return djinn_app->activity->internalDataPath;
}

int djinn_android_take_dirty(void)
{
    int dirty = djinn_dirty;
    djinn_dirty = 0;
    return dirty;
}

int djinn_android_width(void) { return djinn_window_ready ? ANativeWindow_getWidth(djinn_app->window) : 0; }
int djinn_android_height(void) { return djinn_window_ready ? ANativeWindow_getHeight(djinn_app->window) : 0; }
void* djinn_android_window(void) { return djinn_window_ready ? djinn_app->window : NULL; }

// The screen density in dpi (160 is a scale of 1).
int djinn_android_density(void)
{
    if (djinn_app == NULL || djinn_app->config == NULL) return 160;
    int density = AConfiguration_getDensity(djinn_app->config);
    return density > 0 ? density : 160;
}

// 1 when the system is in night mode.
int djinn_android_night(void)
{
    if (djinn_app == NULL || djinn_app->config == NULL) return 0;
    return (AConfiguration_getUiModeNight(djinn_app->config) == ACONFIGURATION_UI_MODE_NIGHT_YES) ? 1 : 0;
}

// Copies an RGBA frame to the window (the window format is RGBA_8888, the same byte order). 1 on success.
int djinn_android_present(const uint32_t* pixels, int width, int height)
{
    if (!djinn_window_ready) return 0;
    ANativeWindow* window = djinn_app->window;
    ANativeWindow_setBuffersGeometry(window, width, height, WINDOW_FORMAT_RGBA_8888);
    ANativeWindow_Buffer buffer;
    if (ANativeWindow_lock(window, &buffer, NULL) != 0) return 0;
    int rows = height < buffer.height ? height : buffer.height;
    int columns = width < buffer.width ? width : buffer.width;
    for (int y = 0; y < rows; y++)
        memcpy((uint32_t*)buffer.bits + (size_t)y * buffer.stride, pixels + (size_t)y * width, (size_t)columns * 4);
    ANativeWindow_unlockAndPost(window);
    return 1;
}

// The next touch event: action 0 down, 1 up, 2 move, 3 cancel; 'fingers' is how many are down (1 or 2, the first two),
// (x, y) the first and (x2, y2) the second. 0 when the queue is empty.
int djinn_android_next_touch(float* x, float* y, int* action, int* fingers, float* x2, float* y2)
{
    if (djinn_touch_tail == djinn_touch_head) return 0;
    *x = djinn_touches[djinn_touch_tail].x;
    *y = djinn_touches[djinn_touch_tail].y;
    *action = djinn_touches[djinn_touch_tail].action;
    *fingers = djinn_touches[djinn_touch_tail].fingers;
    *x2 = djinn_touches[djinn_touch_tail].x2;
    *y2 = djinn_touches[djinn_touch_tail].y2;
    djinn_touch_tail = (djinn_touch_tail + 1) % TOUCH_CAPACITY;
    return 1;
}

// The next key event: action 0 down, 1 up; 'unicode' is the printable character it types (0 for none), US layout.
// The soft keyboard's own composition (other layouts, emoji, suggestions) needs a text input connection: a later step.
static int printable(djinn_key_t key);

int djinn_android_next_key(int* code, int* meta, int* action, int* unicode)
{
    // from the soft keyboard: committed text arrives as characters, other keys as key presses
    djinn_injected_t injected;
    int have = 0;
    pthread_mutex_lock(&djinn_inject_lock);
    if (djinn_inject_tail != djinn_inject_head)
    {
        injected = djinn_injected[djinn_inject_tail];
        djinn_inject_tail = (djinn_inject_tail + 1) % INJECT_CAPACITY;
        have = 1;
    }
    pthread_mutex_unlock(&djinn_inject_lock);
    if (have)
    {
        *action = 0;
        if (injected.text)
        {
            *code = 0;
            *meta = 0;
            *unicode = injected.value;
        }
        else
        {
            djinn_key_t key = { injected.value, injected.meta, 0 };
            *code = key.code;
            *meta = key.meta;
            *unicode = 0;
        }
        return 1;
    }
    if (djinn_key_tail == djinn_key_head) return 0;
    djinn_key_t key = djinn_keys[djinn_key_tail];
    djinn_key_tail = (djinn_key_tail + 1) % KEY_CAPACITY;
    *code = key.code;
    *meta = key.meta;
    *action = key.action;
    *unicode = printable(key);
    return 1;
}

static int printable(djinn_key_t key)
{
    int shift = (key.meta & AMETA_SHIFT_ON) != 0;
    int c = 0;
    if (key.code >= AKEYCODE_A && key.code <= AKEYCODE_Z) c = (shift ? 'A' : 'a') + (key.code - AKEYCODE_A);
    else if (key.code >= AKEYCODE_0 && key.code <= AKEYCODE_9)
    {
        static const char shifted[] = ")!@#$%^&*(";
        c = shift ? shifted[key.code - AKEYCODE_0] : '0' + (key.code - AKEYCODE_0);
    }
    else switch (key.code)
    {
    case AKEYCODE_SPACE: c = ' '; break;
    case AKEYCODE_COMMA: c = shift ? '<' : ','; break;
    case AKEYCODE_PERIOD: c = shift ? '>' : '.'; break;
    case AKEYCODE_MINUS: c = shift ? '_' : '-'; break;
    case AKEYCODE_EQUALS: c = shift ? '+' : '='; break;
    case AKEYCODE_LEFT_BRACKET: c = shift ? '{' : '['; break;
    case AKEYCODE_RIGHT_BRACKET: c = shift ? '}' : ']'; break;
    case AKEYCODE_BACKSLASH: c = shift ? '|' : '\\'; break;
    case AKEYCODE_SEMICOLON: c = shift ? ':' : ';'; break;
    case AKEYCODE_APOSTROPHE: c = shift ? '"' : '\''; break;
    case AKEYCODE_SLASH: c = shift ? '?' : '/'; break;
    case AKEYCODE_AT: c = '@'; break;
    case AKEYCODE_PLUS: c = '+'; break;
    case AKEYCODE_STAR: c = '*'; break;
    case AKEYCODE_POUND: c = '#'; break;
    case AKEYCODE_GRAVE: c = shift ? '~' : '`'; break;
    default: break;
    }
    return c;
}

// Shows or hides the soft keyboard.
static JNIEnv* jni(void);

void djinn_android_keyboard(int show)
{
    if (djinn_app == NULL) return;
    // DjinnActivity has the text-editor view that makes the keyboard open; a plain NativeActivity only has the system call
    JNIEnv* e = jni();
    if (e != NULL)
    {
        jobject activity = djinn_app->activity->clazz;
        jclass activity_class = (*e)->GetObjectClass(e, activity);
        jmethodID method = (*e)->GetMethodID(e, activity_class, show ? "showKeyboard" : "hideKeyboard", "()V");
        if (method != NULL)
        {
            (*e)->CallVoidMethod(e, activity, method);
            (*e)->DeleteLocalRef(e, activity_class);
            if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
            return;
        }
        if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
        (*e)->DeleteLocalRef(e, activity_class);
    }
    if (show) ANativeActivity_showSoftInput(djinn_app->activity, ANATIVEACTIVITY_SHOW_SOFT_INPUT_IMPLICIT);
    else ANativeActivity_hideSoftInput(djinn_app->activity, 0);
}

// ---- insets (JNI) ---------------------------------------------------------------------------------------------------

static __thread JNIEnv* djinn_env = NULL;

static JNIEnv* jni(void)
{
    if (djinn_env == NULL)
    {
        JavaVM* vm = djinn_app->activity->vm;
        if ((*vm)->AttachCurrentThread(vm, &djinn_env, NULL) != JNI_OK) djinn_env = NULL;
    }
    return djinn_env;
}

// Window insets in pixels, as left, top, right, bottom: the system bars and the display cutout, with the soft keyboard
// added to the bottom while it is shown. All zero before API 30 (the window is then laid out inside the bars already).
void djinn_android_insets(int* out)
{
    out[0] = out[1] = out[2] = out[3] = 0;
    pthread_mutex_lock(&djinn_inject_lock);
    int from_java = djinn_java_insets_set;
    if (from_java) memcpy(out, djinn_java_insets, sizeof djinn_java_insets);
    pthread_mutex_unlock(&djinn_inject_lock);
    if (from_java) return;
    JNIEnv* e = jni();
    if (e == NULL || djinn_app == NULL) return;
    jobject activity = djinn_app->activity->clazz;
    jclass activity_class = (*e)->GetObjectClass(e, activity);
    jmethodID get_window = (*e)->GetMethodID(e, activity_class, "getWindow", "()Landroid/view/Window;");
    jobject window = get_window != NULL ? (*e)->CallObjectMethod(e, activity, get_window) : NULL;
    jobject decor = NULL;
    if (window != NULL)
    {
        jclass window_class = (*e)->GetObjectClass(e, window);
        jmethodID get_decor = (*e)->GetMethodID(e, window_class, "getDecorView", "()Landroid/view/View;");
        if (get_decor != NULL) decor = (*e)->CallObjectMethod(e, window, get_decor);
        (*e)->DeleteLocalRef(e, window_class);
    }
    jobject insets = NULL;
    jclass view_class = NULL;
    if (decor != NULL)
    {
        view_class = (*e)->GetObjectClass(e, decor);
        jmethodID get_root = (*e)->GetMethodID(e, view_class, "getRootWindowInsets", "()Landroid/view/WindowInsets;");
        if (get_root != NULL) insets = (*e)->CallObjectMethod(e, decor, get_root);
    }
    if (insets != NULL)
    {
        jclass insets_class = (*e)->GetObjectClass(e, insets);
        jmethodID get_insets = (*e)->GetMethodID(e, insets_class, "getInsets", "(I)Landroid/graphics/Insets;");
        if (get_insets == NULL)
        {
            // before API 30: the deprecated system window insets (the keyboard is part of the bottom one)
            if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
            const char* names[4] = {"getSystemWindowInsetLeft", "getSystemWindowInsetTop", "getSystemWindowInsetRight", "getSystemWindowInsetBottom"};
            for (int i = 0; i < 4; i++)
            {
                jmethodID getter = (*e)->GetMethodID(e, insets_class, names[i], "()I");
                if (getter != NULL) out[i] = (*e)->CallIntMethod(e, insets, getter);
                else if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
            }
        }
        else
        {
            // Type.systemBars() | Type.displayCutout() = 7 | 128, then Type.ime() = 8
            jobject bars = (*e)->CallObjectMethod(e, insets, get_insets, 135);
            jobject ime = (*e)->CallObjectMethod(e, insets, get_insets, 8);
            if (bars != NULL)
            {
                jclass c = (*e)->GetObjectClass(e, bars);
                out[0] = (*e)->GetIntField(e, bars, (*e)->GetFieldID(e, c, "left", "I"));
                out[1] = (*e)->GetIntField(e, bars, (*e)->GetFieldID(e, c, "top", "I"));
                out[2] = (*e)->GetIntField(e, bars, (*e)->GetFieldID(e, c, "right", "I"));
                out[3] = (*e)->GetIntField(e, bars, (*e)->GetFieldID(e, c, "bottom", "I"));
                (*e)->DeleteLocalRef(e, c);
                (*e)->DeleteLocalRef(e, bars);
            }
            if (ime != NULL)
            {
                jclass c = (*e)->GetObjectClass(e, ime);
                int keyboard = (*e)->GetIntField(e, ime, (*e)->GetFieldID(e, c, "bottom", "I"));
                if (keyboard > out[3]) out[3] = keyboard;
                (*e)->DeleteLocalRef(e, c);
                (*e)->DeleteLocalRef(e, ime);
            }
        }
        (*e)->DeleteLocalRef(e, insets_class);
        (*e)->DeleteLocalRef(e, insets);
    }
    if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
    if (view_class != NULL) (*e)->DeleteLocalRef(e, view_class);
    if (decor != NULL) (*e)->DeleteLocalRef(e, decor);
    if (window != NULL) (*e)->DeleteLocalRef(e, window);
    (*e)->DeleteLocalRef(e, activity_class);
}

// ---- clipboard (JNI) ------------------------------------------------------------------------------------------------

static __thread char* djinn_clip = NULL;

static jobject clipboard_manager(JNIEnv* e)
{
    jobject activity = djinn_app->activity->clazz;
    jclass activity_class = (*e)->GetObjectClass(e, activity);
    jmethodID get_service = (*e)->GetMethodID(e, activity_class, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jstring name = (*e)->NewStringUTF(e, "clipboard");
    jobject manager = get_service != NULL ? (*e)->CallObjectMethod(e, activity, get_service, name) : NULL;
    (*e)->DeleteLocalRef(e, name);
    (*e)->DeleteLocalRef(e, activity_class);
    return manager;
}

// Replaces the clipboard text (UTF-8).
void djinn_android_clipboard_set(const char* text, int length)
{
    JNIEnv* e = jni();
    if (e == NULL || djinn_app == NULL) return;
    char* terminated = (char*)malloc((size_t)length + 1);
    if (terminated == NULL) return;
    memcpy(terminated, text, (size_t)length);
    terminated[length] = 0;
    jobject manager = clipboard_manager(e);
    if (manager != NULL)
    {
        jclass data_class = (*e)->FindClass(e, "android/content/ClipData");
        jmethodID new_text = (*e)->GetStaticMethodID(e, data_class, "newPlainText",
            "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;");
        jstring label = (*e)->NewStringUTF(e, "djinn");
        jstring value = (*e)->NewStringUTF(e, terminated);
        jobject clip = (*e)->CallStaticObjectMethod(e, data_class, new_text, label, value);
        jclass manager_class = (*e)->GetObjectClass(e, manager);
        jmethodID set_clip = (*e)->GetMethodID(e, manager_class, "setPrimaryClip", "(Landroid/content/ClipData;)V");
        if (clip != NULL && set_clip != NULL) (*e)->CallVoidMethod(e, manager, set_clip, clip);
        (*e)->DeleteLocalRef(e, manager_class);
        (*e)->DeleteLocalRef(e, clip);
        (*e)->DeleteLocalRef(e, value);
        (*e)->DeleteLocalRef(e, label);
        (*e)->DeleteLocalRef(e, data_class);
        (*e)->DeleteLocalRef(e, manager);
    }
    if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
    free(terminated);
}

// The clipboard text as UTF-8 (valid until the next call), or NULL when it holds none.
const char* djinn_android_clipboard_get(int* length)
{
    JNIEnv* e = jni();
    free(djinn_clip);
    djinn_clip = NULL;
    if (e == NULL || djinn_app == NULL) return NULL;
    jobject manager = clipboard_manager(e);
    if (manager != NULL)
    {
        jclass manager_class = (*e)->GetObjectClass(e, manager);
        jmethodID get_clip = (*e)->GetMethodID(e, manager_class, "getPrimaryClip", "()Landroid/content/ClipData;");
        jobject clip = get_clip != NULL ? (*e)->CallObjectMethod(e, manager, get_clip) : NULL;
        if (clip != NULL)
        {
            jclass clip_class = (*e)->GetObjectClass(e, clip);
            jmethodID count = (*e)->GetMethodID(e, clip_class, "getItemCount", "()I");
            jmethodID item_at = (*e)->GetMethodID(e, clip_class, "getItemAt", "(I)Landroid/content/ClipData$Item;");
            if (count != NULL && item_at != NULL && (*e)->CallIntMethod(e, clip, count) > 0)
            {
                jobject item = (*e)->CallObjectMethod(e, clip, item_at, 0);
                jclass item_class = (*e)->GetObjectClass(e, item);
                jmethodID coerce = (*e)->GetMethodID(e, item_class, "coerceToText", "(Landroid/content/Context;)Ljava/lang/CharSequence;");
                jobject sequence = coerce != NULL ? (*e)->CallObjectMethod(e, item, coerce, djinn_app->activity->clazz) : NULL;
                if (sequence != NULL)
                {
                    jclass object_class = (*e)->FindClass(e, "java/lang/Object");
                    jmethodID to_string = (*e)->GetMethodID(e, object_class, "toString", "()Ljava/lang/String;");
                    jstring text = (jstring)(*e)->CallObjectMethod(e, sequence, to_string);
                    if (text != NULL)
                    {
                        const char* chars = (*e)->GetStringUTFChars(e, text, NULL);
                        if (chars != NULL)
                        {
                            djinn_clip = strdup(chars);
                            (*e)->ReleaseStringUTFChars(e, text, chars);
                        }
                        (*e)->DeleteLocalRef(e, text);
                    }
                    (*e)->DeleteLocalRef(e, object_class);
                    (*e)->DeleteLocalRef(e, sequence);
                }
                (*e)->DeleteLocalRef(e, item_class);
                (*e)->DeleteLocalRef(e, item);
            }
            (*e)->DeleteLocalRef(e, clip_class);
            (*e)->DeleteLocalRef(e, clip);
        }
        (*e)->DeleteLocalRef(e, manager_class);
        (*e)->DeleteLocalRef(e, manager);
    }
    if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
    if (djinn_clip != NULL) *length = (int)strlen(djinn_clip);
    return djinn_clip;
}

// ---- fonts ----------------------------------------------------------------------------------------------------------

typedef struct { stbtt_fontinfo info; unsigned char* data; int loaded; int tried; } djinn_face_t;
static djinn_face_t djinn_faces[2];
static __thread unsigned char* djinn_glyph = NULL;

static djinn_face_t* face_for(unsigned weight)
{
    int bold = weight >= 600;
    djinn_face_t* face = &djinn_faces[bold];
    if (!face->tried)
    {
        face->tried = 1;
        const char* paths[4];
        if (bold) { paths[0] = "/system/fonts/DroidSans-Bold.ttf"; paths[1] = "/system/fonts/Roboto-Regular.ttf"; }
        else { paths[0] = "/system/fonts/RobotoStatic-Regular.ttf"; paths[1] = "/system/fonts/DroidSans.ttf"; }
        paths[2] = "/system/fonts/Roboto-Regular.ttf";
        paths[3] = "/system/fonts/DroidSans.ttf";
        for (int i = 0; i < 4 && !face->loaded; i++)
        {
            FILE* file = fopen(paths[i], "rb");
            if (file == NULL) continue;
            fseek(file, 0, SEEK_END);
            long size = ftell(file);
            fseek(file, 0, SEEK_SET);
            unsigned char* data = (unsigned char*)malloc((size_t)size);
            if (data != NULL && fread(data, 1, (size_t)size, file) == (size_t)size
                && stbtt_InitFont(&face->info, data, stbtt_GetFontOffsetForIndex(data, 0)))
            {
                face->data = data;
                face->loaded = 1;
            }
            else free(data);
            fclose(file);
        }
    }
    return face->loaded ? face : NULL;
}

float djinn_font_advance(uint32_t code, float size, uint32_t weight)
{
    djinn_face_t* face = face_for(weight);
    if (face == NULL) return size * 0.5f;
    int advance, bearing;
    stbtt_GetCodepointHMetrics(&face->info, (int)code, &advance, &bearing);
    return (float)advance * stbtt_ScaleForMappingEmToPixels(&face->info, size);
}

// Rasterizes one glyph; the bitmap stays valid until the next call. Returns 0 for a glyph without pixels.
int djinn_font_rasterize(uint32_t code, float size, uint32_t weight, uint32_t phase, int* width, int* height, int* bearing_x,
    int* bearing_y, unsigned char** pixels)
{
    djinn_face_t* face = face_for(weight);
    if (face == NULL) return 0;
    if (djinn_glyph != NULL) { stbtt_FreeBitmap(djinn_glyph, NULL); djinn_glyph = NULL; }
    float scale = stbtt_ScaleForMappingEmToPixels(&face->info, size);
    int w = 0, h = 0, off_x = 0, off_y = 0;
    unsigned char* bitmap = stbtt_GetCodepointBitmapSubpixel(&face->info, scale, scale, (float)phase / 4.0f, 0.0f, (int)code, &w, &h,
        &off_x, &off_y);
    if (bitmap == NULL || w == 0 || h == 0) { if (bitmap != NULL) stbtt_FreeBitmap(bitmap, NULL); return 0; }
    djinn_glyph = bitmap;
    *width = w;
    *height = h;
    *bearing_x = off_x;
    *bearing_y = -off_y;
    *pixels = bitmap;
    return 1;
}

void djinn_font_metrics(float size, uint32_t weight, float* ascent, float* descent)
{
    djinn_face_t* face = face_for(weight);
    if (face == NULL) { *ascent = size * 0.9f; *descent = size * 0.25f; return; }
    int up, down, gap;
    stbtt_GetFontVMetrics(&face->info, &up, &down, &gap);
    float scale = stbtt_ScaleForMappingEmToPixels(&face->info, size);
    *ascent = (float)up * scale;
    *descent = (float)(-down) * scale;
}
