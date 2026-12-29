#include "internal.h"
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

static atomic_int thread_cap;

void pd_set_concurrency(int threads) {
  atomic_store(&thread_cap, threads > 0 ? threads : 0);
}

int pd_cpu_count(void) {
  long n = sysconf(_SC_NPROCESSORS_ONLN);
  int cap = atomic_load(&thread_cap);
  if (n < 1) n = 1;
  return cap && cap < n ? cap : (int)n;
}

typedef struct {
  pd_task_fn fn;
  void *ctx;
  int count;
  atomic_int next;
} pfor_state;

static void *pfor_worker(void *arg) {
  pfor_state *s = (pfor_state *)arg;
  for (;;) {
    int i = atomic_fetch_add(&s->next, 1);
    if (i >= s->count) break;
    s->fn(s->ctx, i);
  }
  return NULL;
}

void pd_parallel_for(int count, int threads, pd_task_fn fn, void *ctx) {
  if (count <= 0) return;
  int cap = atomic_load(&thread_cap);
  if (threads <= 0) threads = pd_cpu_count();
  if (cap && threads > cap) threads = cap;
  if (threads > count) threads = count;
  if (threads > 256) threads = 256;
  pfor_state s;
  s.fn = fn;
  s.ctx = ctx;
  s.count = count;
  atomic_init(&s.next, 0);
  pthread_t tid[256];
  int started = 0;
  /* musl gives threads 128 KB, too little for the codecs */
  pthread_attr_t attr;
  int sized = !pthread_attr_init(&attr);
  if (sized) pthread_attr_setstacksize(&attr, 2u << 20);
  for (int t = 1; t < threads; t++) {
    if (pthread_create(&tid[started], sized ? &attr : NULL, pfor_worker, &s) == 0) started++;
  }
  if (sized) pthread_attr_destroy(&attr);
  pfor_worker(&s);
  for (int t = 0; t < started; t++) pthread_join(tid[t], NULL);
}
