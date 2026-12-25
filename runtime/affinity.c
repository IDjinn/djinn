#include "runtime_internal.h"

/* CPU and NUMA placement (std::sys CpuAffinity).
 *
 * Every coroutine runs on the event-loop thread, so pinning that thread keeps all of them on one CPU, or on the CPUs of
 * one NUMA node, whatever they suspend on. A task can also say where its background work runs; without that, a worker
 * stays on the NUMA node of a pinned loop, near the memory it shares with it, and never on the loop's own CPU only.
 *
 * An affinity is one number: 0 for any CPU, 1 + n for CPU n, -1 - n for NUMA node n. */

#define DJINN_AFFINITY_KEY (-1)
#define DJINN_AFFINITY_INVALID (-4)
#define DJINN_AFFINITY_DENIED (-2)

static int64_t loop_affinity = 0;

#ifdef _WIN32
static INIT_ONCE initial_once = INIT_ONCE_STATIC_INIT;
static GROUP_AFFINITY initial_affinity;
static DWORD loop_thread = 0;

static BOOL CALLBACK read_initial_affinity(PINIT_ONCE once, PVOID argument, PVOID* context)
{
    (void)once;
    (void)argument;
    (void)context;
    GetThreadGroupAffinity(GetCurrentThread(), &initial_affinity);
    return TRUE;
}

/* The group of a CPU numbered across all groups. */
static int find_cpu(int64_t cpu, GROUP_AFFINITY* out)
{
    const WORD groups = GetActiveProcessorGroupCount();
    for (WORD group = 0; group < groups; group++)
    {
        const DWORD count = GetActiveProcessorCount(group);
        if (cpu < (int64_t)count)
        {
            out->Group = group;
            out->Mask = (KAFFINITY)1 << cpu;
            return 1;
        }
        cpu -= count;
    }
    return 0;
}

static int64_t place_thread(int64_t affinity)
{
    InitOnceExecuteOnce(&initial_once, read_initial_affinity, NULL, NULL);
    GROUP_AFFINITY wanted;
    memset(&wanted, 0, sizeof(wanted));
    if (affinity == 0)
    {
        wanted = initial_affinity;
    }
    else if (affinity > 0)
    {
        if (!find_cpu(affinity - 1, &wanted)) return DJINN_AFFINITY_INVALID;
    }
    else
    {
        const int64_t node = -1 - affinity;
        if (node > 0xFFFF || !GetNumaNodeProcessorMaskEx((USHORT)node, &wanted) || wanted.Mask == 0) return DJINN_AFFINITY_INVALID;
    }
    if (SetThreadGroupAffinity(GetCurrentThread(), &wanted, NULL)) return 0;
    return GetLastError() == ERROR_ACCESS_DENIED ? DJINN_AFFINITY_DENIED : DJINN_AFFINITY_INVALID;
}

int32_t __djinn_cpu_current(void)
{
    PROCESSOR_NUMBER number;
    GetCurrentProcessorNumberEx(&number);
    int32_t before = 0;
    for (WORD group = 0; group < number.Group; group++) before += (int32_t)GetActiveProcessorCount(group);
    return before + number.Number;
}

int32_t __djinn_numa_node_of(int32_t cpu)
{
    GROUP_AFFINITY place;
    if (cpu < 0 || !find_cpu(cpu, &place)) return -1;
    PROCESSOR_NUMBER number;
    memset(&number, 0, sizeof(number));
    number.Group = place.Group;
    while (!((place.Mask >> number.Number) & 1)) number.Number++;
    USHORT node = 0;
    return GetNumaProcessorNodeEx(&number, &node) && node != 0xFFFF ? (int32_t)node : 0;
}

int32_t __djinn_numa_node_count(void)
{
    ULONG highest = 0;
    return GetNumaHighestNodeNumber(&highest) ? (int32_t)highest + 1 : 1;
}

#define THIS_THREAD() GetCurrentThreadId()
#else
#define DJINN_MAX_NODES 1024

static pthread_once_t initial_once = PTHREAD_ONCE_INIT;
static cpu_set_t initial_affinity;
static pthread_t loop_thread;

static void read_initial_affinity(void)
{
    if (sched_getaffinity(0, sizeof(initial_affinity), &initial_affinity) == 0) return;
    CPU_ZERO(&initial_affinity);
    for (int cpu = 0; cpu < CPU_SETSIZE; cpu++) CPU_SET(cpu, &initial_affinity);
}

/* The CPUs of a node from a list such as "0-3,8-11". A system without NUMA information is one node with every CPU. */
static int read_node(int64_t node, cpu_set_t* out)
{
    CPU_ZERO(out);
    char path[96];
    snprintf(path, sizeof(path), "/sys/devices/system/node/node%lld/cpulist", (long long)node);
    FILE* file = fopen(path, "r");
    if (!file)
    {
        if (node != 0) return 0;
        for (int cpu = 0; cpu < CPU_SETSIZE; cpu++) CPU_SET(cpu, out);
        return 1;
    }
    int first;
    while (fscanf(file, "%d", &first) == 1)
    {
        int last = first;
        int next = fgetc(file);
        if (next == '-')
        {
            if (fscanf(file, "%d", &last) != 1) break;
            next = fgetc(file);
        }
        for (int cpu = first; cpu <= last && cpu < CPU_SETSIZE; cpu++) CPU_SET(cpu, out);
        if (next != ',') break;
    }
    fclose(file);
    return 1;
}

static int64_t place_thread(int64_t affinity)
{
    pthread_once(&initial_once, read_initial_affinity);
    cpu_set_t wanted;
    if (affinity == 0)
    {
        wanted = initial_affinity;
    }
    else if (affinity > 0)
    {
        if (affinity > CPU_SETSIZE) return DJINN_AFFINITY_INVALID;
        CPU_ZERO(&wanted);
        CPU_SET((int)(affinity - 1), &wanted);
    }
    else
    {
        if (!read_node(-1 - affinity, &wanted)) return DJINN_AFFINITY_INVALID;
        CPU_AND(&wanted, &wanted, &initial_affinity);
        if (CPU_COUNT(&wanted) == 0) return DJINN_AFFINITY_INVALID;
    }
    if (sched_setaffinity(0, sizeof(wanted), &wanted) == 0) return 0;
    return errno == EPERM ? DJINN_AFFINITY_DENIED : DJINN_AFFINITY_INVALID;
}

int32_t __djinn_cpu_current(void)
{
    const int cpu = sched_getcpu();
    return cpu < 0 ? 0 : cpu;
}

int32_t __djinn_numa_node_count(void)
{
    int highest = 0;
    FILE* file = fopen("/sys/devices/system/node/possible", "r");
    if (!file) return 1;
    int number;
    while (fscanf(file, "%d", &number) == 1)
    {
        highest = number;
        if (fgetc(file) == EOF) break;
    }
    fclose(file);
    return highest < DJINN_MAX_NODES ? highest + 1 : DJINN_MAX_NODES;
}

int32_t __djinn_numa_node_of(int32_t cpu)
{
    if (cpu < 0 || cpu >= CPU_SETSIZE) return -1;
    const int32_t nodes = __djinn_numa_node_count();
    cpu_set_t held;
    for (int32_t node = 0; node < nodes; node++)
    {
        if (read_node(node, &held) && CPU_ISSET(cpu, &held)) return node;
    }
    return -1;
}

#define THIS_THREAD() pthread_self()
#endif

static int64_t node_of_affinity(int64_t affinity)
{
    if (affinity <= 0) return affinity;
    const int32_t node = __djinn_numa_node_of((int32_t)(affinity - 1));
    return node < 0 ? 0 : -1 - (int64_t)node;
}

/* Places the calling thread, once: a thread already there costs one thread-local read. */
static int64_t apply_affinity(int64_t affinity)
{
    if (djinn_thread_affinity() == affinity) return 0;
    const int64_t status = place_thread(affinity);
    if (status == 0) djinn_set_thread_affinity(affinity);
    return status;
}

static int64_t parse_affinity(const char* text)
{
    int sign = 0;
    if (strncmp(text, "cpu:", 4) == 0) { sign = 1; text += 4; }
    else if (strncmp(text, "node:", 5) == 0) { sign = -1; text += 5; }
    char* end = NULL;
    const long number = sign ? strtol(text, &end, 10) : 0;
    if (!sign || end == text || *end != '\0' || number < 0 || number > 0xFFFF) return 0;
    return sign * (1 + (int64_t)number);
}

/* Called by the thread that will run the event loop. DJINN_AFFINITY=cpu:N or node:N pins it without a change in the
 * program; an invalid value is ignored. */
void djinn_affinity_start(void)
{
    loop_thread = THIS_THREAD();
    const char* text = getenv("DJINN_AFFINITY");
    if (text && djinn_thread_affinity() == 0) apply_affinity(parse_affinity(text));
    __atomic_store_n(&loop_affinity, djinn_thread_affinity(), __ATOMIC_RELEASE);
}

/* Where work sent by the running task goes. Several threads share the work of a parallel loop, so they get the node of a
 * CPU instead of the CPU. */
int64_t djinn_affinity_for_work(int shared)
{
    int64_t affinity = 0;
    if (__djinn_async_local_get(DJINN_AFFINITY_KEY, &affinity, sizeof(affinity)) && affinity != 0)
    {
        return shared ? node_of_affinity(affinity) : affinity;
    }
    return __atomic_load_n(&loop_affinity, __ATOMIC_ACQUIRE) == 0 ? 0 : node_of_affinity(loop_affinity);
}

/* A place that no longer exists leaves the thread where it is: the work runs anyway. */
void djinn_affinity_apply(int64_t affinity)
{
    apply_affinity(affinity);
}

/* For a thread of the runtime that starts. On Linux it inherits the CPUs of the thread that created it, which may be the
 * loop pinned to a single one. */
void djinn_affinity_follow_loop(void)
{
    const int64_t loop = __atomic_load_n(&loop_affinity, __ATOMIC_ACQUIRE);
    if (loop != 0) apply_affinity(node_of_affinity(loop));
}

/* Pins the calling thread. In a task that is the event loop, so it moves every task. */
int64_t __djinn_affinity_pin(int64_t affinity)
{
    const int64_t status = apply_affinity(affinity);
#ifdef _WIN32
    const int is_loop = djinn_rt.running && loop_thread == GetCurrentThreadId();
#else
    const int is_loop = djinn_rt.running && pthread_equal(loop_thread, pthread_self());
#endif
    if (status == 0 && is_loop) __atomic_store_n(&loop_affinity, affinity, __ATOMIC_RELEASE);
    return status;
}

/* The place for the background work of the running task and of the tasks it starts. 0 leaves it to the loop's node. */
int64_t __djinn_affinity_set_task(int64_t affinity)
{
    if (affinity > 0 && (affinity > INT32_MAX || __djinn_numa_node_of((int32_t)(affinity - 1)) < 0)) return DJINN_AFFINITY_INVALID;
    if (affinity < 0 && -1 - affinity >= __djinn_numa_node_count()) return DJINN_AFFINITY_INVALID;
    __djinn_async_local_set(DJINN_AFFINITY_KEY, affinity != 0 ? &affinity : NULL, sizeof(affinity));
    return 0;
}

int64_t __djinn_affinity_of_task(void)
{
    int64_t affinity = 0;
    __djinn_async_local_get(DJINN_AFFINITY_KEY, &affinity, sizeof(affinity));
    return affinity;
}

int64_t __djinn_affinity_of_thread(void)
{
    return djinn_thread_affinity();
}
