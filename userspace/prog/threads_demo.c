// Threads and thread-local storage: four threads each count in their own
// `__thread` variables (which start with the program's initial values, not
// whatever another thread left), keep their own errno, and add their
// totals to a shared one under a mutex. Prints "threads ok" if every check
// held, and what failed otherwise.

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>

#define THREADS 4

static __thread int counter = 5;               // .tdata
static __thread char name[16];                 // .tbss
static __thread long long big[64] = {1, 2, 3};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long long total;
static int failures;

static void fail(const char* what) {
    pthread_mutex_lock(&lock);
    printf("failed: %s\n", what);
    failures++;
    pthread_mutex_unlock(&lock);
}

static void* work(void* arg) {
    long id = (long)arg;
    if (counter != 5 || name[0] || big[2] != 3 || big[63]) fail("a new thread's TLS starts as the image");
    snprintf(name, sizeof name, "thread %ld", id);
    errno = (int)(100 + id);
    for (int i = 0; i < 100000; i++) counter++;
    sched_yield();
    if (counter != 100005) fail("TLS counter");
    if (errno != 100 + id) fail("errno is the thread's own");
    char want[16];
    snprintf(want, sizeof want, "thread %ld", id);
    if (strcmp(name, want)) fail("TLS string");
    pthread_mutex_lock(&lock);
    total += counter;
    pthread_mutex_unlock(&lock);
    return (void*)(id * 10);
}

int main(void) {
    counter = 1;
    strcpy(name, "main");
    errno = 7;
    pthread_t t[THREADS];
    for (long i = 0; i < THREADS; i++)
        if (pthread_create(&t[i], NULL, work, (void*)i)) fail("pthread_create");
    for (long i = 0; i < THREADS; i++) {
        void* r;
        if (pthread_join(t[i], &r) || (long)r != i * 10) fail("pthread_join's result");
    }
    if (counter != 1 || strcmp(name, "main")) fail("main's TLS untouched by the others");
    if (errno != 7) fail("main's errno untouched by the others");
    if (total != 100005LL * THREADS) fail("total");
    printf(failures ? "%d failed\n" : "threads ok\n", failures);
    return failures != 0;
}
