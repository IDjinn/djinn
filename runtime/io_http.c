/* HTTP requests for std::net::HttpClient. TLS, certificates and proxies come from the system: WinHTTP on Windows,
 * java.net.HttpURLConnection on Android and libcurl (loaded when the first request is made, so nothing links against it)
 * elsewhere. A request runs on a thread of its own and its coroutine resumes on the loop thread. */
#include "runtime_internal.h"

#ifdef _WIN32
#include <winhttp.h>
#elif defined(__ANDROID__)
#include <jni.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#endif

/* The values of std::net::HttpFailure. */
enum
{
    DJINN_HTTP_OK = 0,
    DJINN_HTTP_BAD_REQUEST = 1,
    DJINN_HTTP_NETWORK = 2,
    DJINN_HTTP_TIMEOUT = 3,
    DJINN_HTTP_TLS = 4,
    DJINN_HTTP_TOO_LARGE = 5,
    DJINN_HTTP_UNSUPPORTED = 6
};

enum { DJINN_HTTP_METHOD, DJINN_HTTP_URL, DJINN_HTTP_HEADERS, DJINN_HTTP_BODY, DJINN_HTTP_FIELDS };

typedef struct
{
    char* data;
    int64_t length;
    int64_t capacity;
} djinn_http_text;

typedef struct
{
    djinn_http_text field[DJINN_HTTP_FIELDS];
    int64_t timeout_ms;
    int64_t max_bytes;
    int32_t status;
    int32_t failure;
    djinn_http_text body;
    djinn_http_text headers;
} djinn_http_t;

static int http_append(djinn_http_text* text, const void* data, int64_t length)
{
    if (length < 0 || length > INT64_MAX / 4 - text->length) return 0;
    if (text->length + length + 1 > text->capacity)
    {
        int64_t wanted = text->capacity ? text->capacity : 256;
        while (wanted < text->length + length + 1) wanted *= 2;
        char* grown = (char*)__djinn_realloc(text->data, (size_t)wanted);
        if (!grown) return 0;
        text->data = grown;
        text->capacity = wanted;
    }
    if (length > 0) memcpy(text->data + text->length, data, (size_t)length);
    text->length += length;
    text->data[text->length] = 0;
    return 1;
}

/* Adds received bytes to the body; 0 (and the failure) when it passes the limit of the request. */
static int http_receive(djinn_http_t* request, const void* data, int64_t length)
{
    if (request->body.length + length > request->max_bytes || !http_append(&request->body, data, length))
    {
        request->failure = DJINN_HTTP_TOO_LARGE;
        return 0;
    }
    return 1;
}

/* A method, URL or header with a control character could smuggle a second header or request into the connection. */
static int http_is_clean(const djinn_http_text* text, int lines)
{
    for (int64_t i = 0; i < text->length; i++)
    {
        const unsigned char c = (unsigned char)text->data[i];
        if (c >= 32 && c != 127) continue;
        if (lines && (c == '\r' || c == '\n' || c == '\t')) continue;
        return 0;
    }
    return 1;
}

static int http_starts_with(const char* text, const char* prefix)
{
    for (; *prefix; text++, prefix++)
    {
        char c = *text;
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != *prefix) return 0;
    }
    return 1;
}

static int http_is_valid(const djinn_http_t* request)
{
    const djinn_http_text* url = &request->field[DJINN_HTTP_URL];
    if (url->length == 0 || !(http_starts_with(url->data, "http://") || http_starts_with(url->data, "https://"))) return 0;
    if (request->field[DJINN_HTTP_METHOD].length == 0) return 0;
    return http_is_clean(&request->field[DJINN_HTTP_METHOD], 0) && http_is_clean(url, 0)
        && http_is_clean(&request->field[DJINN_HTTP_HEADERS], 1);
}

/* The next non-empty "Name: value" line of the headers from *at on; 0 when there is none. */
static int http_next_header(const djinn_http_text* headers, int64_t* at, const char** line, int64_t* length)
{
    while (*at < headers->length)
    {
        const int64_t start = *at;
        int64_t end = start;
        while (end < headers->length && headers->data[end] != '\n') end++;
        *at = end + 1;
        while (end > start && headers->data[end - 1] == '\r') end--;
        if (end > start && memchr(headers->data + start, ':', (size_t)(end - start)))
        {
            *line = headers->data + start;
            *length = end - start;
            return 1;
        }
    }
    return 0;
}

#ifdef _WIN32

/* winhttp.dll is loaded on the first request: a program that makes none neither imports it nor needs it to link. */
typedef struct
{
    HINTERNET(WINAPI* open)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
    BOOL(WINAPI* crack)(LPCWSTR, DWORD, DWORD, LPURL_COMPONENTS);
    HINTERNET(WINAPI* connect)(HINTERNET, LPCWSTR, INTERNET_PORT, DWORD);
    HINTERNET(WINAPI* open_request)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD);
    BOOL(WINAPI* set_timeouts)(HINTERNET, int, int, int, int);
    BOOL(WINAPI* add_headers)(HINTERNET, LPCWSTR, DWORD, DWORD);
    BOOL(WINAPI* send)(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
    BOOL(WINAPI* receive)(HINTERNET, LPVOID);
    BOOL(WINAPI* query_headers)(HINTERNET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
    BOOL(WINAPI* read)(HINTERNET, LPVOID, DWORD, LPDWORD);
    BOOL(WINAPI* close)(HINTERNET);
} djinn_winhttp_t;

static djinn_winhttp_t winhttp;
static int winhttp_ready = 0;
static INIT_ONCE winhttp_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK winhttp_load(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
    (void)once;
    (void)parameter;
    (void)context;
    HMODULE library = LoadLibraryExW(L"winhttp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) return TRUE;
    int found = 1;
#define DJINN_WINHTTP(member, name)                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        *(FARPROC*)&winhttp.member = GetProcAddress(library, name);                                                    \
        found = found && winhttp.member != NULL;                                                                       \
    } while (0)
    DJINN_WINHTTP(open, "WinHttpOpen");
    DJINN_WINHTTP(crack, "WinHttpCrackUrl");
    DJINN_WINHTTP(connect, "WinHttpConnect");
    DJINN_WINHTTP(open_request, "WinHttpOpenRequest");
    DJINN_WINHTTP(set_timeouts, "WinHttpSetTimeouts");
    DJINN_WINHTTP(add_headers, "WinHttpAddRequestHeaders");
    DJINN_WINHTTP(send, "WinHttpSendRequest");
    DJINN_WINHTTP(receive, "WinHttpReceiveResponse");
    DJINN_WINHTTP(query_headers, "WinHttpQueryHeaders");
    DJINN_WINHTTP(read, "WinHttpReadData");
    DJINN_WINHTTP(close, "WinHttpCloseHandle");
#undef DJINN_WINHTTP
    winhttp_ready = found;
    return TRUE;
}

static wchar_t* http_wide(const char* text, int64_t length)
{
    if (length > INT32_MAX) return NULL;
    const int needed = length > 0 ? MultiByteToWideChar(CP_UTF8, 0, text, (int)length, NULL, 0) : 0;
    wchar_t* wide = (wchar_t*)calloc((size_t)needed + 1, sizeof(wchar_t));
    if (wide && needed > 0) MultiByteToWideChar(CP_UTF8, 0, text, (int)length, wide, needed);
    return wide;
}

static int http_failure_of(DWORD error)
{
    if (error == ERROR_WINHTTP_TIMEOUT) return DJINN_HTTP_TIMEOUT;
    if (error == ERROR_WINHTTP_SECURE_FAILURE || error == ERROR_WINHTTP_CLIENT_AUTH_CERT_NEEDED) return DJINN_HTTP_TLS;
    if (error == ERROR_WINHTTP_INVALID_URL || error == ERROR_WINHTTP_UNRECOGNIZED_SCHEME) return DJINN_HTTP_BAD_REQUEST;
    return DJINN_HTTP_NETWORK;
}

static void http_perform(djinn_http_t* request)
{
    InitOnceExecuteOnce(&winhttp_once, winhttp_load, NULL, NULL);
    if (!winhttp_ready)
    {
        request->failure = DJINN_HTTP_UNSUPPORTED;
        return;
    }
    const djinn_http_text* url = &request->field[DJINN_HTTP_URL];
    const djinn_http_text* body = &request->field[DJINN_HTTP_BODY];
    wchar_t* address = http_wide(url->data, url->length);
    wchar_t* method = http_wide(request->field[DJINN_HTTP_METHOD].data, request->field[DJINN_HTTP_METHOD].length);
    wchar_t* host = NULL;
    HINTERNET session = NULL, connection = NULL, handle = NULL;
    URL_COMPONENTS parts;
    memset(&parts, 0, sizeof(parts));
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = (DWORD)-1;
    parts.dwUrlPathLength = (DWORD)-1;
    parts.dwExtraInfoLength = (DWORD)-1;
    if (!address || !method || !winhttp.crack(address, 0, 0, &parts) || parts.dwHostNameLength == 0
        || body->length > (int64_t)0x7fffffff)
    {
        request->failure = DJINN_HTTP_BAD_REQUEST;
        goto done;
    }
    host = (wchar_t*)calloc((size_t)parts.dwHostNameLength + 1, sizeof(wchar_t));
    if (!host) goto failed;
    memcpy(host, parts.lpszHostName, parts.dwHostNameLength * sizeof(wchar_t));
    session = winhttp.open(L"djinn", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    /* WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY needs Windows 8.1 */
    if (!session) session = winhttp.open(L"djinn", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) goto failed;
    const int timeout = request->timeout_ms > 0x7fffffff ? 0x7fffffff : (int)request->timeout_ms;
    winhttp.set_timeouts(session, timeout, timeout, timeout, timeout);
    connection = winhttp.connect(session, host, parts.nPort, 0);
    if (!connection) goto failed;
    /* the path and the query are the rest of the URL; a fragment stays on this side */
    wchar_t* path = parts.lpszUrlPath;
    wchar_t* fragment = path ? wcschr(path, L'#') : NULL;
    if (fragment) *fragment = 0;
    handle = winhttp.open_request(connection, method, path && *path ? path : L"/", NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!handle) goto failed;
    int64_t at = 0, length = 0;
    const char* line = NULL;
    while (http_next_header(&request->field[DJINN_HTTP_HEADERS], &at, &line, &length))
    {
        wchar_t* header = http_wide(line, length);
        if (header) winhttp.add_headers(handle, header, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        free(header);
    }
    const int64_t deadline = __djinn_monotonic_precise_ms() + request->timeout_ms;
    if (!winhttp.send(handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, body->length ? body->data : WINHTTP_NO_REQUEST_DATA,
            (DWORD)body->length, (DWORD)body->length, 0)
        || !winhttp.receive(handle, NULL))
        goto failed;
    DWORD status = 0, size = sizeof(status);
    if (!winhttp.query_headers(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
            &status, &size, WINHTTP_NO_HEADER_INDEX))
        goto failed;
    request->status = (int32_t)status;
    size = 0;
    winhttp.query_headers(handle, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &size, WINHTTP_NO_HEADER_INDEX);
    if (size > 0)
    {
        wchar_t* raw = (wchar_t*)calloc(1, (size_t)size + sizeof(wchar_t));
        if (raw && winhttp.query_headers(handle, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw, &size, WINHTTP_NO_HEADER_INDEX))
        {
            const int needed = WideCharToMultiByte(CP_UTF8, 0, raw, -1, NULL, 0, NULL, NULL);
            char* utf8 = needed > 0 ? (char*)malloc((size_t)needed) : NULL;
            if (utf8)
            {
                WideCharToMultiByte(CP_UTF8, 0, raw, -1, utf8, needed, NULL, NULL);
                http_append(&request->headers, utf8, needed - 1);
                free(utf8);
            }
        }
        free(raw);
    }
    char chunk[16384];
    for (;;)
    {
        DWORD got = 0;
        if (!winhttp.read(handle, chunk, sizeof(chunk), &got)) goto failed;
        if (got == 0) break;
        if (!http_receive(request, chunk, got)) break;
        if (__djinn_monotonic_precise_ms() > deadline)
        {
            request->failure = DJINN_HTTP_TIMEOUT;
            break;
        }
    }
    goto done;
failed:
    request->failure = http_failure_of(GetLastError());
done:
    if (handle) winhttp.close(handle);
    if (connection) winhttp.close(connection);
    if (session) winhttp.close(session);
    free(host);
    free(method);
    free(address);
}

#elif defined(__ANDROID__)

/* Defined by the host of an app (android_host.c); a command line program has no Java machine. */
extern JavaVM* djinn_android_vm(void) __attribute__((weak));

static int http_java_failure(JNIEnv* env)
{
    jthrowable thrown = (*env)->ExceptionOccurred(env);
    if (!thrown) return DJINN_HTTP_NETWORK;
    (*env)->ExceptionDescribe(env);
    (*env)->ExceptionClear(env);
    static const struct { const char* type; int failure; } kinds[] = {
        {"java/net/SocketTimeoutException", DJINN_HTTP_TIMEOUT},
        {"javax/net/ssl/SSLException", DJINN_HTTP_TLS},
        {"java/net/MalformedURLException", DJINN_HTTP_BAD_REQUEST},
        {"java/net/ProtocolException", DJINN_HTTP_BAD_REQUEST},
    };
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
    {
        jclass type = (*env)->FindClass(env, kinds[i].type);
        if (type && (*env)->IsInstanceOf(env, thrown, type)) return kinds[i].failure;
    }
    return DJINN_HTTP_NETWORK;
}

/* A Java string from UTF-8 through a byte array: NewStringUTF takes another encoding and aborts on other bytes. */
static jstring http_java_text(JNIEnv* env, const char* data, int64_t length)
{
    jclass type = (*env)->FindClass(env, "java/lang/String");
    jmethodID make = (*env)->GetMethodID(env, type, "<init>", "([BLjava/lang/String;)V");
    jbyteArray bytes = (*env)->NewByteArray(env, (jsize)length);
    if (!bytes) return NULL;
    (*env)->SetByteArrayRegion(env, bytes, 0, (jsize)length, (const jbyte*)data);
    jstring charset = (*env)->NewStringUTF(env, "UTF-8");
    jstring made = (jstring)(*env)->NewObject(env, type, make, bytes, charset);
    (*env)->DeleteLocalRef(env, charset);
    (*env)->DeleteLocalRef(env, bytes);
    return made;
}

static void http_java_header(JNIEnv* env, djinn_http_t* request, jstring name, jstring value)
{
    const char* key = (*env)->GetStringUTFChars(env, name, NULL);
    const char* text = value ? (*env)->GetStringUTFChars(env, value, NULL) : NULL;
    if (key)
    {
        http_append(&request->headers, key, (int64_t)strlen(key));
        http_append(&request->headers, ": ", 2);
        if (text) http_append(&request->headers, text, (int64_t)strlen(text));
        http_append(&request->headers, "\r\n", 2);
        (*env)->ReleaseStringUTFChars(env, name, key);
    }
    if (text) (*env)->ReleaseStringUTFChars(env, value, text);
}

#define DJINN_HTTP_CHECK()                                                                                             \
    do                                                                                                                 \
    {                                                                                                                  \
        if ((*env)->ExceptionCheck(env)) goto failed;                                                                  \
    } while (0)

static void http_exchange(JNIEnv* env, djinn_http_t* request)
{
    const djinn_http_text* url = &request->field[DJINN_HTTP_URL];
    const djinn_http_text* method = &request->field[DJINN_HTTP_METHOD];
    const djinn_http_text* headers = &request->field[DJINN_HTTP_HEADERS];
    const djinn_http_text* body = &request->field[DJINN_HTTP_BODY];
    jobject connection = NULL;
    jclass url_class = (*env)->FindClass(env, "java/net/URL");
    jmethodID make = (*env)->GetMethodID(env, url_class, "<init>", "(Ljava/lang/String;)V");
    jmethodID open = (*env)->GetMethodID(env, url_class, "openConnection", "()Ljava/net/URLConnection;");
    jclass type = (*env)->FindClass(env, "java/net/HttpURLConnection");
    jmethodID set_connect = (*env)->GetMethodID(env, type, "setConnectTimeout", "(I)V");
    jmethodID set_read = (*env)->GetMethodID(env, type, "setReadTimeout", "(I)V");
    jmethodID set_method = (*env)->GetMethodID(env, type, "setRequestMethod", "(Ljava/lang/String;)V");
    jmethodID set_header = (*env)->GetMethodID(env, type, "addRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V");
    jmethodID set_output = (*env)->GetMethodID(env, type, "setDoOutput", "(Z)V");
    jmethodID get_output = (*env)->GetMethodID(env, type, "getOutputStream", "()Ljava/io/OutputStream;");
    jmethodID get_code = (*env)->GetMethodID(env, type, "getResponseCode", "()I");
    jmethodID get_input = (*env)->GetMethodID(env, type, "getInputStream", "()Ljava/io/InputStream;");
    jmethodID get_error = (*env)->GetMethodID(env, type, "getErrorStream", "()Ljava/io/InputStream;");
    jmethodID get_key = (*env)->GetMethodID(env, type, "getHeaderFieldKey", "(I)Ljava/lang/String;");
    jmethodID get_field = (*env)->GetMethodID(env, type, "getHeaderField", "(I)Ljava/lang/String;");
    jmethodID disconnect = (*env)->GetMethodID(env, type, "disconnect", "()V");
    DJINN_HTTP_CHECK();

    jobject address = (*env)->NewObject(env, url_class, make, http_java_text(env, url->data, url->length));
    DJINN_HTTP_CHECK();
    connection = (*env)->CallObjectMethod(env, address, open);
    DJINN_HTTP_CHECK();
    const jint timeout = request->timeout_ms > 0x7fffffff ? 0x7fffffff : (jint)request->timeout_ms;
    (*env)->CallVoidMethod(env, connection, set_connect, timeout);
    (*env)->CallVoidMethod(env, connection, set_read, timeout);
    (*env)->CallVoidMethod(env, connection, set_method, http_java_text(env, method->data, method->length));
    DJINN_HTTP_CHECK();
    int64_t at = 0, length = 0;
    const char* line = NULL;
    while (http_next_header(headers, &at, &line, &length))
    {
        const char* colon = (const char*)memchr(line, ':', (size_t)length);
        const char* value = colon + 1;
        while (value < line + length && (*value == ' ' || *value == '\t')) value++;
        jstring name = http_java_text(env, line, colon - line);
        jstring text = http_java_text(env, value, line + length - value);
        (*env)->CallVoidMethod(env, connection, set_header, name, text);
        DJINN_HTTP_CHECK();
        (*env)->DeleteLocalRef(env, name);
        (*env)->DeleteLocalRef(env, text);
    }
    if (body->length > 0)
    {
        (*env)->CallVoidMethod(env, connection, set_output, JNI_TRUE);
        jobject output = (*env)->CallObjectMethod(env, connection, get_output);
        DJINN_HTTP_CHECK();
        jclass stream = (*env)->FindClass(env, "java/io/OutputStream");
        jbyteArray bytes = (*env)->NewByteArray(env, (jsize)body->length);
        DJINN_HTTP_CHECK();
        (*env)->SetByteArrayRegion(env, bytes, 0, (jsize)body->length, (const jbyte*)body->data);
        (*env)->CallVoidMethod(env, output, (*env)->GetMethodID(env, stream, "write", "([B)V"), bytes);
        DJINN_HTTP_CHECK();
        (*env)->CallVoidMethod(env, output, (*env)->GetMethodID(env, stream, "close", "()V"));
        DJINN_HTTP_CHECK();
    }
    request->status = (*env)->CallIntMethod(env, connection, get_code);
    DJINN_HTTP_CHECK();
    for (jint i = 0; i < 256; i++)
    {
        jstring value = (jstring)(*env)->CallObjectMethod(env, connection, get_field, i);
        jstring name = (jstring)(*env)->CallObjectMethod(env, connection, get_key, i);
        if (!value && !name) break;
        if (name) http_java_header(env, request, name, value);
        (*env)->DeleteLocalRef(env, name);
        (*env)->DeleteLocalRef(env, value);
    }
    jobject input = (*env)->CallObjectMethod(env, connection, request->status >= 400 ? get_error : get_input);
    DJINN_HTTP_CHECK();
    if (input)
    {
        jclass stream = (*env)->FindClass(env, "java/io/InputStream");
        jmethodID read = (*env)->GetMethodID(env, stream, "read", "([B)I");
        jbyteArray bytes = (*env)->NewByteArray(env, 16384);
        DJINN_HTTP_CHECK();
        const int64_t deadline = __djinn_monotonic_precise_ms() + request->timeout_ms;
        char chunk[16384];
        for (;;)
        {
            const jint got = (*env)->CallIntMethod(env, input, read, bytes);
            DJINN_HTTP_CHECK();
            if (got < 0) break;
            (*env)->GetByteArrayRegion(env, bytes, 0, got, (jbyte*)chunk);
            if (!http_receive(request, chunk, got)) break;
            if (__djinn_monotonic_precise_ms() > deadline)
            {
                request->failure = DJINN_HTTP_TIMEOUT;
                break;
            }
        }
        (*env)->CallVoidMethod(env, input, (*env)->GetMethodID(env, stream, "close", "()V"));
        DJINN_HTTP_CHECK();
    }
    (*env)->CallVoidMethod(env, connection, disconnect);
    (*env)->ExceptionClear(env);
    return;
failed:
    request->failure = http_java_failure(env);
    if (connection) (*env)->CallVoidMethod(env, connection, disconnect);
    (*env)->ExceptionClear(env);
}

static void http_perform(djinn_http_t* request)
{
    JavaVM* machine = djinn_android_vm ? djinn_android_vm() : NULL;
    JNIEnv* env = NULL;
    if (!machine || (*machine)->AttachCurrentThread(machine, &env, NULL) != JNI_OK)
    {
        request->failure = DJINN_HTTP_UNSUPPORTED;
        return;
    }
    http_exchange(env, request);
    /* the thread ends after this request, and an attached thread must not */
    (*machine)->DetachCurrentThread(machine);
}

#else

/* The part of the stable ABI of libcurl used here. */
typedef struct
{
    int (*global_init)(long);
    void* (*init)(void);
    int (*option)(void*, int, ...);
    int (*perform)(void*);
    int (*info)(void*, int, ...);
    void (*cleanup)(void*);
    void* (*append)(void*, const char*);
    void (*free_list)(void*);
} djinn_curl_t;

enum
{
    CURL_OPT_WRITE_DATA = 10001, CURL_OPT_URL = 10002, CURL_OPT_POST_FIELDS = 10015, CURL_OPT_HTTP_HEADER = 10023,
    CURL_OPT_HEADER_DATA = 10029, CURL_OPT_CUSTOM_REQUEST = 10036, CURL_OPT_USER_AGENT = 10018, CURL_OPT_NO_BODY = 44,
    CURL_OPT_FOLLOW_LOCATION = 52, CURL_OPT_POST_FIELD_SIZE = 60, CURL_OPT_MAX_REDIRECTS = 68, CURL_OPT_NO_SIGNAL = 99,
    CURL_OPT_TIMEOUT_MS = 155, CURL_OPT_PROTOCOLS = 181, CURL_OPT_REDIRECT_PROTOCOLS = 182,
    CURL_OPT_WRITE_FUNCTION = 20011, CURL_OPT_HEADER_FUNCTION = 20079, CURL_INFO_RESPONSE_CODE = 0x200002
};

static djinn_curl_t curl;
static int curl_ready = 0;
static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void curl_load(void)
{
    static const char* const names[] = {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.4.dylib", "libcurl.so"};
    void* library = NULL;
    for (size_t i = 0; !library && i < sizeof(names) / sizeof(names[0]); i++) library = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!library) return;
    int found = 1;
#define DJINN_CURL(member, name)                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        *(void**)&curl.member = dlsym(library, name);                                                                  \
        found = found && curl.member != NULL;                                                                          \
    } while (0)
    DJINN_CURL(global_init, "curl_global_init");
    DJINN_CURL(init, "curl_easy_init");
    DJINN_CURL(option, "curl_easy_setopt");
    DJINN_CURL(perform, "curl_easy_perform");
    DJINN_CURL(info, "curl_easy_getinfo");
    DJINN_CURL(cleanup, "curl_easy_cleanup");
    DJINN_CURL(append, "curl_slist_append");
    DJINN_CURL(free_list, "curl_slist_free_all");
#undef DJINN_CURL
    /* CURL_GLOBAL_DEFAULT */
    curl_ready = found && curl.global_init(3L) == 0;
}

static size_t http_curl_body(char* data, size_t size, size_t count, void* request)
{
    return http_receive((djinn_http_t*)request, data, (int64_t)(size * count)) ? size * count : 0;
}

static size_t http_curl_header(char* data, size_t size, size_t count, void* argument)
{
    djinn_http_t* request = (djinn_http_t*)argument;
    /* a redirect sends the headers of every response: only the last ones are kept */
    if (size * count >= 5 && http_starts_with(data, "http/")) request->headers.length = 0;
    if (request->headers.length + (int64_t)(size * count) > 65536) return 0;
    return http_append(&request->headers, data, (int64_t)(size * count)) ? size * count : 0;
}

static void http_perform(djinn_http_t* request)
{
    pthread_once(&curl_once, curl_load);
    void* handle = curl_ready ? curl.init() : NULL;
    if (!handle)
    {
        request->failure = DJINN_HTTP_UNSUPPORTED;
        return;
    }
    const djinn_http_text* method = &request->field[DJINN_HTTP_METHOD];
    const djinn_http_text* body = &request->field[DJINN_HTTP_BODY];
    void* list = NULL;
    int64_t at = 0, length = 0;
    const char* line = NULL;
    while (http_next_header(&request->field[DJINN_HTTP_HEADERS], &at, &line, &length))
    {
        char* header = strndup(line, (size_t)length);
        if (header) list = curl.append(list, header);
        free(header);
    }
    curl.option(handle, CURL_OPT_URL, request->field[DJINN_HTTP_URL].data);
    curl.option(handle, CURL_OPT_USER_AGENT, "djinn");
    curl.option(handle, CURL_OPT_NO_SIGNAL, 1L);
    curl.option(handle, CURL_OPT_TIMEOUT_MS, (long)request->timeout_ms);
    curl.option(handle, CURL_OPT_FOLLOW_LOCATION, 1L);
    curl.option(handle, CURL_OPT_MAX_REDIRECTS, 10L);
    curl.option(handle, CURL_OPT_PROTOCOLS, 3L);
    curl.option(handle, CURL_OPT_REDIRECT_PROTOCOLS, 3L);
    if (body->length > 0)
    {
        curl.option(handle, CURL_OPT_POST_FIELD_SIZE, (long)body->length);
        curl.option(handle, CURL_OPT_POST_FIELDS, body->data);
    }
    if (strcmp(method->data, "HEAD") == 0) curl.option(handle, CURL_OPT_NO_BODY, 1L);
    else if (!(strcmp(method->data, "GET") == 0 && body->length == 0)) curl.option(handle, CURL_OPT_CUSTOM_REQUEST, method->data);
    if (list) curl.option(handle, CURL_OPT_HTTP_HEADER, list);
    curl.option(handle, CURL_OPT_WRITE_FUNCTION, http_curl_body);
    curl.option(handle, CURL_OPT_WRITE_DATA, request);
    curl.option(handle, CURL_OPT_HEADER_FUNCTION, http_curl_header);
    curl.option(handle, CURL_OPT_HEADER_DATA, request);
    const int code = curl.perform(handle);
    if (code != 0 && request->failure == DJINN_HTTP_OK)
    {
        if (code == 1 || code == 3) request->failure = DJINN_HTTP_BAD_REQUEST;
        else if (code == 28) request->failure = DJINN_HTTP_TIMEOUT;
        else if (code == 35 || code == 51 || code == 53 || code == 54 || code == 58 || code == 59 || code == 60 || code == 77)
            request->failure = DJINN_HTTP_TLS;
        else request->failure = DJINN_HTTP_NETWORK;
    }
    long status = 0;
    if (curl.info(handle, CURL_INFO_RESPONSE_CODE, &status) == 0) request->status = (int32_t)status;
    curl.cleanup(handle);
    if (list) curl.free_list(list);
}

#endif

static void http_run(void* argument)
{
    djinn_http_t* request = (djinn_http_t*)argument;
    if (!http_is_valid(request))
    {
        request->failure = DJINN_HTTP_BAD_REQUEST;
        return;
    }
    http_perform(request);
    if (request->failure != DJINN_HTTP_OK) request->body.length = 0;
}

void* __djinn_http_new(void)
{
    djinn_http_t* request = (djinn_http_t*)__djinn_alloc_zeroed(sizeof(djinn_http_t));
    DJINN_ASSERT(request, "Out of memory");
    request->timeout_ms = 30000;
    request->max_bytes = 16 * 1024 * 1024;
    return request;
}

/* Copies a part of the request: the caller's text need not outlive this call. */
void __djinn_http_set(void* handle, int32_t field, const void* data, int64_t length)
{
    djinn_http_t* request = (djinn_http_t*)handle;
    if (field < 0 || field >= DJINN_HTTP_FIELDS) return;
    request->field[field].length = 0;
    int copied = http_append(&request->field[field], data, length);
    DJINN_ASSERT(copied, "Out of memory");
}

void __djinn_http_limits(void* handle, int64_t timeout_ms, int64_t max_bytes)
{
    djinn_http_t* request = (djinn_http_t*)handle;
    if (timeout_ms > 0) request->timeout_ms = timeout_ms;
    if (max_bytes > 0) request->max_bytes = max_bytes;
}

/* Sends the request off the loop thread; the coroutine, which suspends right after, resumes when the answer is in. */
void __djinn_http_start(void* handle, void* coro)
{
    __djinn_thread_run(http_run, handle, coro);
}

int32_t __djinn_http_failure(void* handle) { return ((djinn_http_t*)handle)->failure; }

int32_t __djinn_http_status(void* handle) { return ((djinn_http_t*)handle)->status; }

static char* http_take(djinn_http_text* text, int64_t* length)
{
    if (!text->data) http_append(text, "", 0);
    char* data = text->data;
    *length = text->length;
    memset(text, 0, sizeof(*text));
    return data;
}

/* The body and the headers, NUL terminated; the caller releases them with __djinn_free. */
char* __djinn_http_take_body(void* handle, int64_t* length)
{
    return http_take(&((djinn_http_t*)handle)->body, length);
}

char* __djinn_http_take_headers(void* handle, int64_t* length)
{
    return http_take(&((djinn_http_t*)handle)->headers, length);
}

void __djinn_http_free(void* handle)
{
    djinn_http_t* request = (djinn_http_t*)handle;
    for (int i = 0; i < DJINN_HTTP_FIELDS; i++)
        if (request->field[i].data) __djinn_free(request->field[i].data);
    if (request->body.data) __djinn_free(request->body.data);
    if (request->headers.data) __djinn_free(request->headers.data);
    __djinn_free(request);
}
