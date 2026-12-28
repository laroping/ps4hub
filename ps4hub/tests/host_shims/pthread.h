#pragma once
// Just enough pthread for running src/copy_pipeline.h tests on Windows.
#include <condition_variable>
#include <mutex>
#include <thread>
struct pthread_mutex_t { std::mutex m; };
struct pthread_cond_t { std::condition_variable_any c; };
struct pthread_attr_t { int unused; };
typedef std::thread *pthread_t;
extern bool g_failThreadCreate; // lets a test simulate pthread_create failure
inline int pthread_mutex_init(pthread_mutex_t *, void *) { return 0; }
inline int pthread_mutex_destroy(pthread_mutex_t *) { return 0; }
inline int pthread_mutex_lock(pthread_mutex_t *m) { m->m.lock(); return 0; }
inline int pthread_mutex_unlock(pthread_mutex_t *m) { m->m.unlock(); return 0; }
inline int pthread_cond_init(pthread_cond_t *, void *) { return 0; }
inline int pthread_cond_destroy(pthread_cond_t *) { return 0; }
inline int pthread_cond_broadcast(pthread_cond_t *c) { c->c.notify_all(); return 0; }
inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { c->c.wait(m->m); return 0; }
inline int pthread_attr_init(pthread_attr_t *) { return 0; }
inline int pthread_attr_destroy(pthread_attr_t *) { return 0; }
inline int pthread_attr_setstacksize(pthread_attr_t *, size_t) { return 0; }
inline int pthread_create(pthread_t *t, pthread_attr_t *, void *(*fn)(void *), void *arg) {
  if (g_failThreadCreate) return 11;
  *t = new std::thread([=] { fn(arg); });
  return 0;
}
inline int pthread_join(pthread_t t, void **) { t->join(); delete t; return 0; }
