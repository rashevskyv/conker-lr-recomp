// uam on the console: one C function for nv2a_dk.c, for a shader the NRO does
// not have. CMakeLists.txt links this and uamlib into one object and keeps only
// this symbol global: uam carries its own Mesa, and NVK (linked too) another.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uam_api.h"

namespace {

pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t s_cond = PTHREAD_COND_INITIALIZER;
pthread_t s_thread;
int s_started;
const char *s_src;          // the job; NULL: none
int s_frag, s_done;
uam::Result s_res;

// uam is not reentrant and recurses deeply: every call on this one thread, 8 MB of stack
void *worker(void *)
{
    uam::init(true);
    pthread_mutex_lock(&s_lock);
    for (;;) {
        while (!s_src)
            pthread_cond_wait(&s_cond, &s_lock);
        s_res = uam::compileFast(s_frag ? uam::Stage::Fragment : uam::Stage::Vertex, s_src);
        s_src = NULL;
        s_done = 1;
        pthread_cond_broadcast(&s_cond);
    }
    return NULL;
}

}  // namespace

// Waits for the compile (render thread only). 1: *out is a malloc'd .dksh file.
// 0: failed, the reason is in log.
extern "C" int clx_uam_compile(const char *glsl, int frag, unsigned char **out, unsigned *size,
                               char *log, unsigned logn)
{
    int ok = 0;
    pthread_mutex_lock(&s_lock);
    if (!s_started) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 8u << 20);
        s_started = pthread_create(&s_thread, &a, worker, NULL) ? -1 : 1;
        pthread_attr_destroy(&a);
    }
    if (s_started < 0) {
        snprintf(log, logn, "no compile thread");
    } else {
        s_src = glsl;
        s_frag = frag;
        s_done = 0;
        pthread_cond_broadcast(&s_cond);
        while (!s_done)
            pthread_cond_wait(&s_cond, &s_lock);
        snprintf(log, logn, "%s", s_res.log.c_str());
        if (s_res.ok && !s_res.dksh.empty() && (*out = (unsigned char *)malloc(s_res.dksh.size()))) {
            memcpy(*out, s_res.dksh.data(), s_res.dksh.size());
            *size = (unsigned)s_res.dksh.size();
            ok = 1;
        }
    }
    pthread_mutex_unlock(&s_lock);
    return ok;
}
