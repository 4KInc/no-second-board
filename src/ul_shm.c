#include "ul_shm.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

uint64_t ul_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void init_region(struct ul_shm *s)
{
    memset(s, 0, sizeof(*s));
    s->version = UL_SHM_VERSION;
    atomic_store(&s->setpoint_mdeg, 90000);
    atomic_store(&s->advice_limit_mdeg, INT32_MAX);
    atomic_store(&s->oe_safe, 1u);
    atomic_store_explicit(&s->magic, UL_SHM_MAGIC, memory_order_release);
}

struct ul_shm *ul_shm_open(bool create)
{
    int fd = -1;
    bool fresh = false;

    if (create) {
        fd = shm_open(UL_SHM_NAME, O_RDWR | O_CREAT | O_EXCL, 0660);
        if (fd >= 0) {
            fresh = true;
            if (ftruncate(fd, sizeof(struct ul_shm)) != 0) {
                close(fd);
                return NULL;
            }
        } else if (errno != EEXIST) {
            return NULL;
        }
    }
    if (fd < 0) {
        fd = shm_open(UL_SHM_NAME, O_RDWR, 0);
        if (fd < 0)
            return NULL;
    }

    void *p = mmap(NULL, sizeof(struct ul_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return NULL;

    struct ul_shm *s = p;
    if (fresh) {
        init_region(s);
    } else {
        /* Another process is creating it: wait briefly for the magic (init only, not in the loop). */
        for (int i = 0; i < 100 && atomic_load_explicit(&s->magic, memory_order_acquire) != UL_SHM_MAGIC; i++) {
            struct timespec d = { 0, 10 * 1000 * 1000 };
            nanosleep(&d, NULL);
        }
        if (atomic_load_explicit(&s->magic, memory_order_acquire) != UL_SHM_MAGIC || s->version != UL_SHM_VERSION) {
            munmap(p, sizeof(struct ul_shm));
            errno = EPROTO;
            return NULL;
        }
    }
    return s;
}

/* Classic seqlock: the writer makes seq odd, writes, makes it even again. */
#define SEQ_WRITE(box, val)                                                   \
    do {                                                                      \
        uint32_t s0 = atomic_load_explicit(&(box)->seq, memory_order_relaxed); \
        atomic_store_explicit(&(box)->seq, s0 + 1, memory_order_relaxed);     \
        atomic_thread_fence(memory_order_release);                            \
        (box)->v = *(val);                                                    \
        atomic_thread_fence(memory_order_release);                            \
        atomic_store_explicit(&(box)->seq, s0 + 2, memory_order_relaxed);     \
    } while (0)

#define SEQ_READ(box, out, tries)                                                  \
    do {                                                                           \
        for (unsigned i_ = 0; i_ < (tries); i_++) {                                \
            uint32_t a_ = atomic_load_explicit(&(box)->seq, memory_order_acquire); \
            if (a_ & 1u)                                                           \
                continue;                                                          \
            *(out) = (box)->v;                                                     \
            atomic_thread_fence(memory_order_acquire);                             \
            uint32_t b_ = atomic_load_explicit(&(box)->seq, memory_order_relaxed); \
            if (a_ == b_ && a_ != 0)                                               \
                return true;                                                       \
        }                                                                          \
        return false;                                                              \
    } while (0)

void ul_sample_write(struct ul_seq_sample *box, const struct ul_sample *v) { SEQ_WRITE(box, v); }
bool ul_sample_read(struct ul_seq_sample *box, struct ul_sample *out, unsigned tries) { SEQ_READ(box, out, tries); }
void ul_command_write(struct ul_seq_command *box, const struct ul_command *v) { SEQ_WRITE(box, v); }
bool ul_command_read(struct ul_seq_command *box, struct ul_command *out, unsigned tries) { SEQ_READ(box, out, tries); }
