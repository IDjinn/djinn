#define BUILD  "djinn"
#define HIDDEN
#undef inline
#define INLINE  inline
#if defined(_MSC_VER)
#define THREAD_LOCAL  __declspec(thread)
#else
#define THREAD_LOCAL  __thread
#endif
#define PACKAGE_NAME  "libjpeg-turbo"
#define VERSION  "3.2.1"
#if defined(_WIN64) || defined(__LP64__)
#define SIZEOF_SIZE_T  8
#else
#define SIZEOF_SIZE_T  4
#endif
#if !defined(_MSC_VER)
#define HAVE_BUILTIN_CTZL
#endif
#if defined(__has_attribute)
#if __has_attribute(fallthrough)
#define FALLTHROUGH  __attribute__((fallthrough));
#else
#define FALLTHROUGH
#endif
#else
#define FALLTHROUGH
#endif
