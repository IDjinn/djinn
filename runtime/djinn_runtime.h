//
// Djinn Runtime v2 — Header
// Event loop, thread pool, task queue, non-blocking I/O (IOCP/epoll),
// TCP sockets, threading primitives, console I/O
//

#ifndef DJINN_RUNTIME_H
#define DJINN_RUNTIME_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_MSC_VER)
#define likely(x)   (x)
#define unlikely(x) (x)
#define assume(x)   __assume(x)
#define djinn_trap()        __assume(0)
#define djinn_unreachable() __assume(0)
#define DJINN_NORETURN __declspec(noreturn)
#else
#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define assume(x)   __builtin_assume((x))
#define djinn_trap()        __builtin_trap()
#define djinn_unreachable() __builtin_unreachable()
#define DJINN_NORETURN __attribute__((cold, __noreturn__))
#endif

void __djinn_hook_fire(int32_t kind, const char* message, const char* file, uint32_t line);

DJINN_NORETURN
static void djinn_assert_fail(const char* msg, const char* file, const int line, const char* function_name)
{
    __djinn_hook_fire(6, msg, file, (uint32_t)line);
    fprintf(stderr, "[RUNTIME] ASSERTION ERROR: %s\nFile: %s:%d\nFunction: %s\n", msg, file, line, function_name);
    abort();
}

#define DJINN_ASSERT(cond, msg)                                   \
do {                                                              \
    if (unlikely(!(cond))) {                                      \
        djinn_assert_fail(msg, __FILE__, __LINE__, __FUNCTION__); \
        djinn_trap();                                             \
        djinn_unreachable();                                      \
    }                                                             \
    assume(cond);                                                 \
} while (0)

#if defined(_MSC_VER)
#define DJINN_ATTR_NONNULL_1
#define DJINN_ATTR_REALLOC
#define DJINN_ATTR_MALLOC
#define DJINN_ATTR_MALLOC_ALIGNED
#else
#define DJINN_ATTR_NONNULL_1 __attribute__((nonnull(1)))
#define DJINN_ATTR_REALLOC   __attribute__((alloc_size(2), warn_unused_result))
#define DJINN_ATTR_MALLOC    __attribute__((malloc, alloc_size(1), returns_nonnull))
#define DJINN_ATTR_MALLOC_ALIGNED __attribute__((malloc, alloc_size(1), alloc_align(2), returns_nonnull))
#endif

int64_t __djinn_unix_timestamp_ms(void);
int64_t __djinn_monotonic_ms(void);
int64_t __djinn_monotonic_precise_ms(void);
int64_t __djinn_monotonic_us(void);

void* __djinn_realloc(void* pointer, size_t new_size);

void __djinn_free(void* pointer);
void __djinn_closure_drop(void* env);

void* __djinn_alloc(size_t size);
void* __djinn_alloc_zeroed(size_t size);
void* __djinn_malloc(size_t size);

void* __djinn_malloc_aligned(size_t size, size_t alignment);

void __djinn_free_aligned(void* pointer);

// Allocation statistics: out[0..4] = blocks allocated, blocks freed, bytes allocated in all, bytes alive, peak bytes alive.
void __djinn_alloc_stats(uint64_t* out);

#define DJINN_IO_FILE_READ   0
#define DJINN_IO_FILE_WRITE  1
#define DJINN_IO_ACCEPT      2
#define DJINN_IO_CONNECT     3
#define DJINN_IO_RECV        4
#define DJINN_IO_SEND        5



typedef struct
{
    void** items;
    int capacity;
    int head;
    int count;
#ifdef _WIN32
    CRITICAL_SECTION mutex;
    CONDITION_VARIABLE cond;
#else
    pthread_mutex_t mutex;
    pthread_cond_t cond;
#endif
} djinn_task_queue_t;

typedef struct
{
#ifdef _WIN32
    HANDLE* threads;
#else
    pthread_t* threads;
#endif
    int thread_count;      /* worker threads actually running */
    int configured_threads; /* resolved setting (0 = auto became the logical core count) */
    djinn_task_queue_t queue;
    _Atomic int shutdown;
} djinn_thread_pool_t;

typedef struct djinn_io_request
{
    int type; // DJINN_IO_FILE_READ .. DJINN_IO_SEND
    void* buffer;
    int64_t count;
    int64_t result; // bytes read/written or accepted socket
    int64_t* out_result; // pointer to write result back to caller before resume
    int completed;
    void* waiting_coro; // coroutine to resume when done
    struct djinn_io_request* next;
    struct djinn_io_request* previous; // socket requests only, with next
    int cancelled; // its task group was cancelled: the poller ends it

    union
    {
        int fd; // file descriptor (file I/O)
        int64_t socket; // socket handle (socket I/O)
    };

    // Socket-specific (connect/accept)
    int port;
    char addr[64];

#ifdef _WIN32
    OVERLAPPED overlapped; // IOCP overlapped structure
    WSABUF wsabuf; // WSA buffer descriptor
    char accept_buf[2 * (sizeof(struct sockaddr_in) + 16)]; // AcceptEx buffer
    SOCKET accepted_socket; // result socket from AcceptEx
#endif
} djinn_io_request_t;


typedef struct
{
    djinn_thread_pool_t pool;
    djinn_task_queue_t ready_queue; // tasks ready to execute

    // ── File I/O (dedicated blocking thread) ──
    djinn_io_request_t* io_pending; // pending file I/O requests
#ifdef _WIN32
    HANDLE file_io_thread;
    CRITICAL_SECTION file_io_mutex;
    CONDITION_VARIABLE file_io_cond; // a request was queued, or the runtime is shutting down
#else
    pthread_t file_io_thread;
    pthread_mutex_t file_io_mutex;
    pthread_cond_t file_io_cond; // a request was queued, or the runtime is shutting down
#endif

    // ── Socket Poller (IOCP / epoll) ──
#ifdef _WIN32
    HANDLE iocp; // I/O Completion Port
    HANDLE socket_poller_thread;
#else
    int epoll_fd;
    int wake_fd; // eventfd in the epoll set: shutdown wakes the poller through it
    pthread_t socket_poller_thread;
#endif

#ifdef _WIN32
    CRITICAL_SECTION socket_mutex;
#else
    pthread_mutex_t socket_mutex;
#endif

    _Atomic int running; // read by the I/O threads while the main thread shuts the runtime down
} djinn_runtime_t;

typedef struct djinn_context djinn_context_t;
typedef struct djinn_scope djinn_scope_t;

typedef struct
{
    void* handle;
    void* parent;
    djinn_context_t* context; // its AsyncLocal values while it is suspended
    int waiting;
} djinn_coro_entry_t;

void __djinn_runtime_init(int num_threads);
void __djinn_runtime_shutdown(void);

// Process command line. Captured without changing main's signature, so the JIT
// path (which calls main as int(void)) keeps working.
int __djinn_argc(void);
char* __djinn_argv(int index);

// Monotonic clock in microseconds, independent of CLOCKS_PER_SEC.
int64_t __djinn_now_us(void);

// Recursively lists files under `directory` whose name ends with `extension`.
// Returns a malloc'd, path-sorted, newline-separated list (NULL when the directory cannot be read).
char* __djinn_list_files(const char* directory, const char* extension);
// Reads (write == 0: buffers[i] gets a malloc'd NUL-terminated copy, lengths[i] its size) or writes (write != 0: from
// buffers[i], lengths[i] bytes) `count` files. A failed file has lengths[i] == -1. use_uring asks for io_uring (Linux); returns 1 when it was used.
int32_t __djinn_files_batch(int32_t write, int32_t use_uring, const char** paths, char** buffers, int64_t* lengths, int32_t count);
char* __djinn_executable_dir(void);
int __djinn_path_exists(const char* path);
// Creates the missing folders above the last component of `path` (errors are ignored; the file open reports them).
void __djinn_make_parent_directories(const char* path);
// 1 when stdin and stdout are a terminal (prompts can be answered), 0 when piped or redirected.
int __djinn_stdin_is_tty(void);

// Calls a JIT-compiled entry point `int main(void)` at `address` and returns its exit code.
int __djinn_call_entry(void* address);
uint64_t __djinn_call_proc(void* address, const char* data, uint64_t length, char** result);
void __djinn_proc_stub(void);
void* __djinn_jit_security_cookie_address(void);
void __djinn_jit_security_check(uint64_t value);
const char* __djinn_jit_stdio(int32_t index, void** address);
void* __djinn_jit_guard_dispatch(void);
void* __djinn_jit_guard_check(void);
void __djinn_call_method(void* address, void* target);
void* __djinn_call_entry_handle(void* address);
void* __djinn_call_method_handle(void* address, void* target);
void __djinn_reflect_register(void** types, int32_t count);
void __djinn_invoke_register(void** entries, int32_t count);
void* __djinn_invoke_lookup(void* function);
void __djinn_invoke_call(void* thunk, void* target, void** args, void* out);
int32_t __djinn_reflected_count(void);
void* __djinn_reflected_type(int32_t index);

// ── Runtime error reporting (traps: integer overflow, division by zero) ──
//
// The generator bakes a djinn_error_info_t at each trap site and calls
// __djinn_runtime_error, which renders a compile-time-style report
// ( --> file:line:col, source snippet, caret underline, note with the
// operand values) followed by the shadow-stack trace, stores it in
// __djinn_last_error_report (so JIT hosts can capture it) and aborts.

typedef struct djinn_error_info
{
    const char* message;   /* "integer overflow" / "division by zero" */
    const char* file;      /* source file display name */
    const char* line_text; /* source snippet; "" when unavailable */
    uint32_t line;         /* 1-based */
    uint32_t column;       /* 1-based */
    uint32_t length;       /* caret span length (>= 1) */
    uint8_t op;            /* '+','-','*','/','%','n' (negate), 0 = none */
    uint8_t bits;          /* operand width: 8/16/32/64 */
    uint8_t is_signed;
    uint8_t has_operands;  /* 0 => left/right are not meaningful */
    uint64_t left;         /* raw operand bits */
    uint64_t right;        /* raw operand bits (unused for 'n') */
    const char* left_var_name; /* variable name; NULL when not a tracked variable */
    const void* left_var_slot; /* variable storage (identity for its history) */
    const char* right_var_name;
    const void* right_var_slot;
} djinn_error_info_t;

#define DJINN_ERROR_REPORT_SIZE 2048
extern char __djinn_last_error_report[DJINN_ERROR_REPORT_SIZE];

DJINN_NORETURN void __djinn_runtime_error(const djinn_error_info_t* info);
DJINN_NORETURN void __djinn_runtime_error_message(const char* message); /* legacy simple trap */

// Release-build trap: scalar-argument variant of __djinn_runtime_error. The
// generator emits one call per site with no descriptor struct and no per-site
// strings (file/message globals are deduplicated per module); the runtime
// fills a djinn_error_info_t and renders location + operand note without the
// source snippet, variable history or stack trace.
DJINN_NORETURN void __djinn_runtime_error_min(const char* message, const char* file, uint32_t line, uint32_t column,
                               uint8_t op, uint8_t bits, uint8_t is_signed, uint8_t has_operands,
                               uint64_t left, uint64_t right);

// Uncaught djinn exception escaping main() throws: renders a report with the
// error type name ("Type: message", falling back to the builtin tag names),
// the outermost unhandled call site (the origin rises as the error
// propagates) and — when frames exist — the stack snapshot captured at the
// throw site, into __djinn_last_error_report (so JIT hosts can capture it),
// prints it to stderr and aborts.
DJINN_NORETURN void __djinn_uncaught_error(int tag, const char* type_name, const char* message,
                            const char* origin_file, uint32_t origin_line, uint32_t origin_column);

// ── Variable assignment history ──
//
// The generator records each integer variable declaration/assignment with its
// source line; when an operand of a failing operation is a variable, the
// report shows its last DJINN_VAR_HISTORY assignment sites.

#define DJINN_MAX_TRACKED_VARS 128
#define DJINN_VAR_HISTORY 2

void __djinn_var_track(const void* slot, const char* name, const char* line_text, uint32_t line);

// ── Shadow call stack for runtime stack traces ──
//
// The generator pushes a frame at each (sync) function entry, updates the
// top frame's line at call sites, and a post-codegen pass inserts a pop
// before every return. Each thread has its own stack; async/coroutine
// functions do not participate.

#define DJINN_MAX_FRAMES 256

typedef struct djinn_frame
{
    const char* function_name;
    const char* file;
    uint32_t line;
} djinn_frame_t;

void __djinn_frame_push(const char* function_name, const char* file, uint32_t line);
void __djinn_frame_pop(void);
void __djinn_frame_set_line(uint32_t line);

// Snapshots the live shadow stack (top frame's line set to the throw site) so
// the uncaught-exception report keeps the trace after the error unwinds.
void __djinn_capture_error_stack(uint32_t line);

// Heap copy of the rendered stack captured at the last throw (Error.stackTrace).
const char* __djinn_error_stack_text(void);

// Unrecoverable failure (a bug, not an error value): prints the message with the live stack and aborts.
DJINN_NORETURN void __djinn_panic(const char* message, const char* file, uint32_t line);
void __djinn_contract_observed(const char* message, const char* file, uint32_t line);
int32_t __djinn_errno(void);
void __djinn_errno_clear(void);
int32_t __djinn_last_error(void);

// Hooks let a program intercept runtime events (std::system, System.hook). Each kind has one handler; set and take
// return the previous handler. The PANIC hook, void handler(const char* message, const char* file, uint32_t line),
// runs instead of the default report and the process aborts when it returns (like Rust's panic::set_hook). A panic
// raised inside the hook falls back to the default report.
// The libc hooks: EXIT, void handler(), runs at normal process exit (atexit); ABORT, void handler(int32_t signal),
// runs on SIGABRT before the process dies (panics and abort()); CRASH, void handler(int32_t code), runs once on
// SIGSEGV/SIGBUS/SIGFPE/SIGILL (POSIX, the signal number) or on an unhandled exception (Windows, the exception code),
// before the crash report; INTERRUPT, void handler(int32_t signal), runs on SIGINT and SIGTERM.
// The event hooks take the PANIC signature (message, file, line) and run before the default behavior, which still follows
// (an observer, not a replacement): OUT_OF_MEMORY when an allocation fails, ASSERT when an assertion fails, UNCAUGHT_ERROR
// when an error escapes 'main', RUNTIME_ERROR on a trap (overflow, division by zero, bounds), TASK_PANIC on a panic raised
// while a scheduler task runs. A hook that fires another event is not re-entered.
enum
{
    DJINN_HOOK_PANIC = 0,
    DJINN_HOOK_EXIT = 1,
    DJINN_HOOK_ABORT = 2,
    DJINN_HOOK_CRASH = 3,
    DJINN_HOOK_INTERRUPT = 4,
    DJINN_HOOK_OUT_OF_MEMORY = 5,
    DJINN_HOOK_ASSERT = 6,
    DJINN_HOOK_UNCAUGHT_ERROR = 7,
    DJINN_HOOK_RUNTIME_ERROR = 8,
    DJINN_HOOK_TASK_PANIC = 9,
    DJINN_HOOK_COUNT = 10
};
typedef void (*djinn_panic_hook_function)(const char* message, const char* file, uint32_t line);
typedef void (*djinn_exit_hook_function)(void);
typedef void (*djinn_signal_hook_function)(int32_t signal_number);
void* __djinn_hook_set(int32_t kind, void* handler);
void* __djinn_hook_take(int32_t kind);
void __djinn_hook_fire(int32_t kind, const char* message, const char* file, uint32_t line);
extern _Atomic int __djinn_task_depth;
void __djinn_panic_default_report(const char* message, const char* file, uint32_t line);

extern void __djinn_coro_resume(void* handle);
extern int __djinn_coro_done(void* handle);
extern void __djinn_coro_destroy(void* handle);
extern void* __djinn_coro_promise(void* handle, int align);

int64_t __djinn_local_key(int64_t* key);
int32_t __djinn_thread_local_get(int64_t key, void* value, int32_t size);
void __djinn_thread_local_set(int64_t key, const void* value, int32_t size);
int32_t __djinn_async_local_get(int64_t key, void* value, int32_t size);
void __djinn_async_local_set(int64_t key, const void* value, int32_t size);

int64_t __djinn_affinity_pin(int64_t affinity);
int64_t __djinn_affinity_set_task(int64_t affinity);
int64_t __djinn_affinity_of_task(void);
int64_t __djinn_affinity_of_thread(void);
int32_t __djinn_cpu_current(void);
int32_t __djinn_numa_node_of(int32_t cpu);
int32_t __djinn_numa_node_count(void);

void __djinn_spawn(void* coro_handle);
void __djinn_runtime_ensure(void);
int64_t __djinn_loop_poll(int64_t budget_ms);
int32_t __djinn_loop_pending(void);
void __djinn_loop_wait(int64_t milliseconds);
void __djinn_loop_set_waker(void (*waker)(void));
void __djinn_background_run(void (*run)(void*), void* argument, void* coro);
int32_t __djinn_parallel_workers(void);
void __djinn_parallel_for(void (*body)(void*, int32_t), void* context, int32_t count);
int __djinn_event_loop(void* main_handle);
void __djinn_event_loop_run(void* main_handle);

void __djinn_mark_waiting(void* handle);

// ── Task groups (std::sys TaskGroup) ──
void* __djinn_scope_create(void);
void __djinn_scope_release(void* scope);
void __djinn_scope_cancel(void* scope);
int32_t __djinn_scope_cancelled(void* scope);
void __djinn_scope_spawn(void* coro_handle, void* scope);
void __djinn_scope_wait(void* scope, int64_t milliseconds, void* coro);
void __djinn_scope_notify(void* scope);
int64_t __djinn_async_sleep(int64_t milliseconds, void* coro);
void __djinn_await(void* child_handle, void* parent_handle);


int64_t __djinn_async_read(int fd, void* buf, int64_t count, void* coro);
int64_t __djinn_async_write(int fd, void* buf, int64_t count, void* coro);


int64_t __djinn_socket_create(void);
int64_t __djinn_socket_close(int64_t socket_fd);
int64_t __djinn_socket_bind(int64_t socket_fd, const char* address, int port);
int64_t __djinn_socket_listen(int64_t socket_fd, int backlog);
int64_t __djinn_socket_local_port(int64_t socket_fd);
int64_t __djinn_socket_shutdown(int64_t socket_fd);

int64_t __djinn_async_accept(int64_t server_sock, int64_t* out_result, void* coro);
int64_t __djinn_async_connect(int64_t socket_fd, const char* address, int port, int64_t* out_result,
                              void* coro);
int64_t __djinn_async_send(int64_t socket_fd, void* buffer, int64_t count, int64_t* out_result,
                           void* coro);
int64_t __djinn_async_recv(int64_t socket_fd, void* buffer, int64_t count, int64_t* out_result, void* coro);

typedef struct djinn_thread
{
#ifdef _WIN32
    HANDLE handle;
    DWORD id;
#else
    pthread_t handle;
#endif
    void (*func)(void*);
    void* arg;
    volatile int alive;
    int running; // started and not joined yet
} djinn_thread_t;

typedef struct djinn_mutex
{
#ifdef _WIN32
    CRITICAL_SECTION cs;
#else
    pthread_mutex_t mtx;
#endif
} djinn_mutex_t;

djinn_thread_t* __djinn_thread_create(void (*func)(void*), void* arg);
int __djinn_thread_start(djinn_thread_t* thread);
void __djinn_thread_join(djinn_thread_t* thread);
void __djinn_thread_destroy(djinn_thread_t* thread);
int __djinn_thread_is_alive(djinn_thread_t* thread);
void __djinn_thread_sleep(int64_t milliseconds);

djinn_mutex_t* __djinn_mutex_create(void);
void __djinn_mutex_lock(djinn_mutex_t* mutex);
void __djinn_mutex_unlock(djinn_mutex_t* mutex);
int __djinn_mutex_trylock(djinn_mutex_t* mutex);
void __djinn_mutex_destroy(djinn_mutex_t* mutex);


// Child processes with captured stdout/stderr and optional stdin. Output is
// drained by reader threads while the child runs, so a chatty child never
// blocks on a full pipe. On Windows the command line goes to CreateProcess;
// on POSIX it runs through /bin/sh -c.
typedef struct djinn_process djinn_process_t;
djinn_process_t* __djinn_process_start(const char* command_line, const char* stdin_data, int32_t stdin_length);
int32_t __djinn_process_poll(djinn_process_t* process);
// Anchor so a host that JIT-loads the runtime pulls in the debug-info imports (dbghelp) the runtime objects need.
void __djinn_link_debug_support(void);
int32_t __djinn_process_wait(djinn_process_t* process, int32_t timeout_ms);
int32_t __djinn_process_wait_any(djinn_process_t** processes, int32_t count, int32_t timeout_ms);
void __djinn_process_kill(djinn_process_t* process);
int32_t __djinn_process_exit_code(djinn_process_t* process);
int32_t __djinn_process_killed(djinn_process_t* process);
const char* __djinn_process_stdout_data(djinn_process_t* process);
int32_t __djinn_process_stdout_length(djinn_process_t* process);
const char* __djinn_process_stderr_data(djinn_process_t* process);
int32_t __djinn_process_stderr_length(djinn_process_t* process);
void __djinn_process_free(djinn_process_t* process);

// Raw stdin/stdout for protocol servers: binary mode, non-blocking readiness probe, blocking read, full write.
void __djinn_stdio_binary(void);
int32_t __djinn_stdin_pending(void);
int32_t __djinn_stdin_read(void* buffer, int32_t capacity);
int32_t __djinn_stdout_write(const void* data, int32_t length);


#ifdef __cplusplus
}
#endif

#endif // DJINN_RUNTIME_H