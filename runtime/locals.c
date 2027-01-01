#include "runtime_internal.h"

/* Thread-local and task-local values (std::sys ThreadLocal and AsyncLocal).
 *
 * The values are kept in a djinn_context_t: a small reference counted table that is never changed once shared, so a
 * task that starts another one hands it the same table, and a later change by either makes a table of its own. The
 * scheduler makes the table of a coroutine the current one before it resumes it and takes it back when it suspends.
 *
 * The OS slot API is used instead of _Thread_local because the JIT cannot load objects with TLS sections. */

typedef struct
{
    int64_t key;
    void* data;
    int32_t size;
} djinn_local_t;

/* A task group as the runtime sees it. Its tasks keep it alive through their context. */
struct djinn_scope
{
    int32_t references;
    int32_t cancelled;
    djinn_scope_t* parent;
};

struct djinn_context
{
    int32_t references;
    int32_t count;
    djinn_scope_t* scope;
    djinn_local_t values[];
};

typedef struct
{
    djinn_context_t* task;
    djinn_context_t* own;
    int64_t affinity;
} djinn_locals_t;

static int64_t last_key = 0;
static int contexts_used = 0;

#ifdef _WIN32
static INIT_ONCE slot_once = INIT_ONCE_STATIC_INIT;
static DWORD slot = TLS_OUT_OF_INDEXES;
static BOOL CALLBACK create_slot(PINIT_ONCE once, PVOID argument, PVOID* context)
{
    (void)once;
    (void)argument;
    (void)context;
    slot = TlsAlloc();
    return slot != TLS_OUT_OF_INDEXES;
}
#define SLOT_READY() InitOnceExecuteOnce(&slot_once, create_slot, NULL, NULL)
#define SLOT_GET() TlsGetValue(slot)
#define SLOT_SET(value) TlsSetValue(slot, value)
#else
static pthread_once_t slot_once = PTHREAD_ONCE_INIT;
static pthread_key_t slot;
static int slot_created = 0;
static void create_slot(void) { slot_created = pthread_key_create(&slot, NULL) == 0; }
#define SLOT_READY() (pthread_once(&slot_once, create_slot), slot_created)
#define SLOT_GET() pthread_getspecific(slot)
#define SLOT_SET(value) pthread_setspecific(slot, value)
#endif

static djinn_locals_t* thread_locals(int create)
{
    const int ready = SLOT_READY();
    DJINN_ASSERT(ready, "no thread-local slot left");
    djinn_locals_t* locals = (djinn_locals_t*)SLOT_GET();
    if (!locals && create)
    {
        locals = (djinn_locals_t*)calloc(1, sizeof(djinn_locals_t));
        DJINN_ASSERT(locals, "Out of memory");
        SLOT_SET(locals);
    }
    return locals;
}

djinn_context_t* djinn_context_retain(djinn_context_t* context)
{
    if (context) __atomic_add_fetch(&context->references, 1, __ATOMIC_RELAXED);
    return context;
}

void djinn_context_release(djinn_context_t* context)
{
    if (!context || __atomic_sub_fetch(&context->references, 1, __ATOMIC_ACQ_REL) != 0) return;
    for (int32_t i = 0; i < context->count; i++) free(context->values[i].data);
    __djinn_scope_release(context->scope);
    free(context);
}

static djinn_scope_t* retain_scope(djinn_scope_t* scope)
{
    if (scope) __atomic_add_fetch(&scope->references, 1, __ATOMIC_RELAXED);
    return scope;
}

void __djinn_scope_release(void* released)
{
    djinn_scope_t* scope = (djinn_scope_t*)released;
    while (scope && __atomic_sub_fetch(&scope->references, 1, __ATOMIC_ACQ_REL) == 0)
    {
        djinn_scope_t* parent = scope->parent;
        free(scope);
        scope = parent;
    }
}

/* The context of the running task, retained; NULL without one. */
djinn_context_t* djinn_context_current(void)
{
    if (!djinn_contexts_used()) return NULL;
    const djinn_locals_t* locals = thread_locals(0);
    return locals ? djinn_context_retain(locals->task) : NULL;
}

/* Makes a context the current one, taking the caller's reference, and gives back the one it replaces. */
djinn_context_t* djinn_context_swap(djinn_context_t* context)
{
    djinn_locals_t* locals = thread_locals(context != NULL);
    if (!locals) return NULL;
    djinn_context_t* previous = locals->task;
    locals->task = context;
    return previous;
}

/* 0 until the first AsyncLocal is set: a program without them pays one load per resume. */
int djinn_contexts_used(void)
{
    return __atomic_load_n(&contexts_used, __ATOMIC_ACQUIRE);
}

/* Where affinity.c placed the calling thread. */
int64_t djinn_thread_affinity(void)
{
    const djinn_locals_t* locals = thread_locals(0);
    return locals ? locals->affinity : 0;
}

void djinn_set_thread_affinity(int64_t affinity)
{
    thread_locals(1)->affinity = affinity;
}

/* Every thread of the runtime calls this when it ends. */
void djinn_locals_thread_end(void)
{
    djinn_locals_t* locals = thread_locals(0);
    if (!locals) return;
    SLOT_SET(NULL);
    djinn_context_release(locals->task);
    djinn_context_release(locals->own);
    free(locals);
}

static const djinn_local_t* find_local(const djinn_context_t* context, int64_t key)
{
    if (!context) return NULL;
    for (int32_t i = 0; i < context->count; i++)
    {
        if (context->values[i].key == key) return &context->values[i];
    }
    return NULL;
}

/* A new table with the values of context, and value for key (or without key when value is NULL). NULL when empty. */
static djinn_context_t* with_local(const djinn_context_t* context, int64_t key, const void* value, int32_t size)
{
    const int32_t kept = context ? context->count - (find_local(context, key) != NULL) : 0;
    const int32_t count = kept + (value != NULL);
    if (count == 0 && !(context && context->scope)) return NULL;
    djinn_context_t* made = (djinn_context_t*)malloc(sizeof(djinn_context_t) + sizeof(djinn_local_t) * (size_t)count);
    DJINN_ASSERT(made, "Out of memory");
    made->references = 1;
    made->count = 0;
    made->scope = context ? retain_scope(context->scope) : NULL;
    for (int32_t i = 0; i <= (context ? context->count : 0); i++)
    {
        djinn_local_t source;
        if (context && i < context->count)
        {
            source = context->values[i];
            if (source.key == key) continue;
        }
        else
        {
            if (!value) break;
            source = (djinn_local_t){ .key = key, .data = (void*)value, .size = size };
        }
        djinn_local_t* target = &made->values[made->count++];
        target->key = source.key;
        target->size = source.size;
        target->data = malloc(source.size > 0 ? (size_t)source.size : 1);
        DJINN_ASSERT(target->data, "Out of memory");
        memcpy(target->data, source.data, (size_t)source.size);
    }
    return made;
}

djinn_scope_t* djinn_context_scope(const djinn_context_t* context)
{
    return context ? context->scope : NULL;
}

/* A new table with the values of context for a task of a group. */
djinn_context_t* djinn_context_with_scope(const djinn_context_t* context, djinn_scope_t* scope)
{
    const djinn_context_t none = { .references = 1, .count = 0, .scope = scope };
    __atomic_store_n(&contexts_used, 1, __ATOMIC_RELEASE);
    djinn_context_t* made = with_local(context ? context : &none, 0, NULL, 0);
    if (!made) made = with_local(&none, 0, NULL, 0);
    retain_scope(scope);
    if (made->scope) __djinn_scope_release(made->scope);
    made->scope = scope;
    return made;
}

static djinn_scope_t* current_scope(void)
{
    if (!djinn_contexts_used()) return NULL;
    const djinn_locals_t* locals = thread_locals(0);
    return locals ? djinn_context_scope(locals->task) : NULL;
}

/* A scope inside the one of the running task: cancelling that one cancels it too. */
void* __djinn_scope_create(void)
{
    djinn_scope_t* scope = (djinn_scope_t*)malloc(sizeof(djinn_scope_t));
    DJINN_ASSERT(scope, "Out of memory");
    scope->references = 1;
    scope->cancelled = 0;
    scope->parent = retain_scope(current_scope());
    return scope;
}

/* Whether a scope, or the one of the running task when NULL, was cancelled. */
int32_t __djinn_scope_cancelled(void* asked)
{
    for (const djinn_scope_t* scope = asked ? (djinn_scope_t*)asked : current_scope(); scope; scope = scope->parent)
    {
        if (__atomic_load_n(&scope->cancelled, __ATOMIC_ACQUIRE)) return 1;
    }
    return 0;
}

int djinn_task_cancelled(void)
{
    return __djinn_scope_cancelled(NULL);
}

static int32_t read_local(const djinn_context_t* context, int64_t key, void* value, int32_t size)
{
    const djinn_local_t* found = find_local(context, key);
    if (!found) return 0;
    DJINN_ASSERT(found->size == size, "local value read with another type");
    memcpy(value, found->data, (size_t)size);
    return 1;
}

/* The key of a local, given on its first use: a constant initializer cannot make one. Keys are never used again. */
int64_t __djinn_local_key(int64_t* key)
{
    int64_t current = __atomic_load_n(key, __ATOMIC_ACQUIRE);
    if (current != 0) return current;
    const int64_t made = __atomic_add_fetch(&last_key, 1, __ATOMIC_RELAXED);
    return __atomic_compare_exchange_n(key, &current, made, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ? made : current;
}

int32_t __djinn_thread_local_get(int64_t key, void* value, int32_t size)
{
    const djinn_locals_t* locals = thread_locals(0);
    return locals ? read_local(locals->own, key, value, size) : 0;
}

/* value is copied; NULL removes it. */
void __djinn_thread_local_set(int64_t key, const void* value, int32_t size)
{
    djinn_locals_t* locals = thread_locals(value != NULL);
    if (!locals) return;
    const djinn_local_t* found = find_local(locals->own, key);
    if (found && value && found->size == size)
    {
        memcpy(found->data, value, (size_t)size);
        return;
    }
    djinn_context_t* previous = locals->own;
    locals->own = with_local(previous, key, value, size);
    djinn_context_release(previous);
}

int32_t __djinn_async_local_get(int64_t key, void* value, int32_t size)
{
    const djinn_locals_t* locals = thread_locals(0);
    return locals ? read_local(locals->task, key, value, size) : 0;
}

/* value is copied; NULL removes it. Tasks that already have the previous table keep it. */
void __djinn_async_local_set(int64_t key, const void* value, int32_t size)
{
    djinn_locals_t* locals = thread_locals(value != NULL);
    if (!locals) return;
    if (value) __atomic_store_n(&contexts_used, 1, __ATOMIC_RELEASE);
    djinn_context_t* previous = locals->task;
    locals->task = with_local(previous, key, value, size);
    djinn_context_release(previous);
}

/* The tasks of the scope stop waiting for timers and sockets, and do not start to wait for them again. */
void __djinn_scope_cancel(void* cancelled)
{
    __atomic_store_n(&((djinn_scope_t*)cancelled)->cancelled, 1, __ATOMIC_RELEASE);
    djinn_cancel_timers();
    djinn_cancel_sockets();
}
