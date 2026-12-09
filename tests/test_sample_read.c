/* ul_sample_read_within: a clean copy reads at once; a write left half done
 * (seq odd) gives false after about max_ns, never longer than a bounded spin. */
#include "ul_shm.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
    static struct ul_seq_sample box;
    memset(&box, 0, sizeof box);
    struct ul_sample v = { 0 }, out;
    v.pos_mdeg = 12345;
    v.t_ns = 777;
    v.n = 1;

    CHECK(!ul_sample_read_within(&box, &out, UL_SAMPLE_WAIT_NS), "never-written box reads as no sample");

    ul_sample_write(&box, &v);
    uint64_t t0 = ul_now_ns();
    CHECK(ul_sample_read_within(&box, &out, UL_SAMPLE_WAIT_NS), "written box reads");
    CHECK(out.pos_mdeg == 12345 && out.t_ns == 777, "copy matches what was written");
    CHECK(ul_now_ns() - t0 < UL_SAMPLE_WAIT_NS, "clean read does not spin");

    v.pos_mdeg = 1;
    ul_sample_write_begin_only(&box, &v); /* writer stopped mid-write */
    t0 = ul_now_ns();
    bool ok = ul_sample_read_within(&box, &out, UL_SAMPLE_WAIT_NS);
    uint64_t took = ul_now_ns() - t0;
    CHECK(!ok, "half-written box gives no sample");
    CHECK(took >= UL_SAMPLE_WAIT_NS, "it kept trying for the full bound (%llu ns)", (unsigned long long)took);
    CHECK(took < 50 * UL_SAMPLE_WAIT_NS, "and then gave up (%llu ns)", (unsigned long long)took);

    printf("test_sample_read: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
