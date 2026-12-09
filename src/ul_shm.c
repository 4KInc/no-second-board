#include "ul_shm.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

uint64_t ul_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_ms(unsigned ms)
{
    struct timespec d = { (time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L };
    nanosleep(&d, NULL);
}

void *ul_shm_create(const char *name, unsigned size, void (*init)(void *))
{
    int fd = shm_open(name, O_RDWR | O_CREAT, 0644);
    if (fd < 0)
        return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || ((unsigned long)st.st_size < size && ftruncate(fd, size) != 0)) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return NULL;

    struct ul_hdr *h = p;
    if (atomic_load_explicit(&h->magic, memory_order_acquire) != UL_SHM_MAGIC || h->version != UL_SHM_VERSION) {
        /* New object, or one from an older build: start clean. Only this
         * process writes it, so there is no one to race with. */
        memset(p, 0, size);
        h->version = UL_SHM_VERSION;
        if (init)
            init(p);
        atomic_store_explicit(&h->magic, UL_SHM_MAGIC, memory_order_release);
    }
    atomic_store(&h->pid, (int32_t)getpid());
    return p;
}

const void *ul_shm_attach(const char *name, unsigned size, unsigned wait_ms)
{
    for (unsigned waited = 0;; waited += 10) {
        int fd = shm_open(name, O_RDONLY, 0);
        if (fd >= 0) {
            struct stat st;
            if (fstat(fd, &st) == 0 && (unsigned long)st.st_size >= size) {
                void *p = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
                close(fd);
                if (p == MAP_FAILED)
                    return NULL;
                const struct ul_hdr *h = p;
                for (;; waited += 10) {
                    if (atomic_load_explicit(&h->magic, memory_order_acquire) == UL_SHM_MAGIC &&
                        h->version == UL_SHM_VERSION)
                        return p;
                    if (waited >= wait_ms)
                        break;
                    sleep_ms(10);
                }
                munmap(p, size);
                errno = EPROTO;
                return NULL;
            }
            close(fd);
        }
        if (waited >= wait_ms) {
            errno = ENOENT;
            return NULL;
        }
        sleep_ms(10);
    }
}

/*
 * Seqlock. The writer makes seq odd, writes, then makes it even. If a writer
 * died mid-write the seq is left odd; the next writer (a restarted jointd)
 * still goes to an odd value first ((s + 1) | 1), so readers never see an even
 * seq over half-written data.
 */
#define SEQ_WRITE(box, val)                                                    \
    do {                                                                       \
        uint32_t s0 = atomic_load_explicit(&(box)->seq, memory_order_relaxed); \
        uint32_t s1 = (s0 + 1u) | 1u;                                          \
        atomic_store_explicit(&(box)->seq, s1, memory_order_relaxed);          \
        atomic_thread_fence(memory_order_release);                             \
        (box)->v = *(val);                                                     \
        atomic_thread_fence(memory_order_release);                             \
        atomic_store_explicit(&(box)->seq, s1 + 1u, memory_order_relaxed);     \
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
bool ul_sample_read(const struct ul_seq_sample *box, struct ul_sample *out, unsigned tries) { SEQ_READ(box, out, tries); }
bool ul_sample_read_within(const struct ul_seq_sample *box, struct ul_sample *out, uint64_t max_ns)
{
    if (ul_sample_read(box, out, 4))
        return true;
    uint64_t t0 = ul_now_ns();
    do {
        if (ul_sample_read(box, out, 1))
            return true;
    } while (ul_now_ns() - t0 < max_ns);
    return false;
}
void ul_command_write(struct ul_seq_command *box, const struct ul_command *v) { SEQ_WRITE(box, v); }
bool ul_command_read(const struct ul_seq_command *box, struct ul_command *out, unsigned tries) { SEQ_READ(box, out, tries); }

void ul_sample_write_begin_only(struct ul_seq_sample *box, const struct ul_sample *v)
{
    uint32_t s0 = atomic_load_explicit(&box->seq, memory_order_relaxed);
    atomic_store_explicit(&box->seq, (s0 + 1u) | 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    box->v.pos_mdeg = v->pos_mdeg; /* half a record, then the writer "dies" */
}
