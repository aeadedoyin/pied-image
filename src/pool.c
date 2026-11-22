#include "internal.h"
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

int pd_cpu_count(void) {
  long n = sysconf(_SC_NPROCESSORS_ONLN);
  return n > 0 ? (int)n : 1;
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
  if (threads <= 0) threads = pd_cpu_count();
  if (threads > count) threads = count;
  if (threads > 256) threads = 256;
  pfor_state s;
  s.fn = fn;
  s.ctx = ctx;
  s.count = count;
  atomic_init(&s.next, 0);
  pthread_t tid[256];
  int started = 0;
  for (int t = 1; t < threads; t++) {
    if (pthread_create(&tid[started], NULL, pfor_worker, &s) == 0) started++;
  }
  pfor_worker(&s);
  for (int t = 0; t < started; t++) pthread_join(tid[t], NULL);
}
