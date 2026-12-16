/* hashkey_test.c -- host test of src/hashkey.h (EigenScript#3112).
 *
 * Drives hashkey_derive with stub sources and checks:
 *   - no RDRAND, carry never set, all-zeros/all-ones words (alternating, so
 *     the repeat rule cannot be what rejects them), and a value repeated
 *     back to back each fall back to jitter alone (return 0) and the jitter
 *     path ran (TSC was read while waiting for tick edges);
 *   - good RDRAND words are used (return 1) and jitter is still mixed in:
 *     the same RDRAND words with different TSC readings give different keys;
 *   - different RDRAND words with the same jitter give different keys;
 *   - a stuck tick counter cannot hang the derivation (guard bound).
 * `make hashkey-check` builds and runs it. */
#define HASHKEY_EDGE_GUARD 100000ull   /* keep the stuck-tick case fast */
#include "hashkey.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const uint64_t *values;   /* RDRAND outputs, cycled */
    const int *carries;       /* carry flag per output */
    int n, next;
    uint64_t tsc, tsc_step;
    uint64_t tsc_reads;
    uint64_t tick_calls, ticks_every;   /* 0 = the tick never advances */
} Stub;

static int stub_rdrand(uint64_t *out, void *ud) {
    Stub *s = ud;
    int i = s->next++ % s->n;
    *out = s->values[i];
    return s->carries[i];
}
static uint64_t stub_tsc(void *ud) {
    Stub *s = ud;
    s->tsc_reads++;
    s->tsc += s->tsc_step;
    return s->tsc;
}
static uint64_t stub_ticks(void *ud) {
    Stub *s = ud;
    s->tick_calls++;
    return s->ticks_every ? s->tick_calls / s->ticks_every : 0;
}

static int failures;
static void check(int cond, const char *what) {
    printf("%s: %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) failures++;
}

static int derive(Stub *st, int with_rdrand, unsigned char key[16]) {
    HashKeySource src = { with_rdrand ? stub_rdrand : 0, stub_tsc, stub_ticks, st };
    return hashkey_derive(&src, key);
}

static Stub stub(const uint64_t *v, const int *c, int n, uint64_t tsc_step) {
    Stub s;
    memset(&s, 0, sizeof s);
    s.values = v; s.carries = c; s.n = n;
    s.tsc = 1000; s.tsc_step = tsc_step; s.ticks_every = 50;
    return s;
}

static void fallback_case(const char *label, const uint64_t *v, const int *c, int n,
                          int with_rdrand) {
    unsigned char key[16], zero[16] = {0};
    Stub st = stub(v, c, n, 37);
    int used = derive(&st, with_rdrand, key);
    char what[160];
    snprintf(what, sizeof what, "%s: falls back to jitter alone", label);
    check(used == 0, what);
    snprintf(what, sizeof what, "%s: the jitter path read the TSC across tick edges", label);
    check(st.tsc_reads > HASHKEY_TICK_EDGES * 2, what);
    snprintf(what, sizeof what, "%s: the key is not all zeros", label);
    check(memcmp(key, zero, 16) != 0, what);
}

int main(void) {
    static const uint64_t good[] = { 0x0123456789abcdefull, 0xfedcba9876543210ull };
    static const int yes[] = { 1, 1, 1, 1 };
    static const int no[] = { 0, 0 };
    /* Alternating, so the repeat rule alone cannot reject them. */
    static const uint64_t ones_zeros[] = { ~0ull, 0 };
    static const uint64_t zeros_ones[] = { 0, ~0ull };
    static const uint64_t same[] = { 0x5555aaaa5555aaaaull };

    fallback_case("no RDRAND", good, yes, 2, 0);
    fallback_case("RDRAND carry never set", good, no, 2, 1);
    fallback_case("RDRAND alternates all ones and all zeros", ones_zeros, yes, 2, 1);
    fallback_case("RDRAND alternates all zeros and all ones", zeros_ones, yes, 2, 1);
    fallback_case("RDRAND repeats one value", same, yes, 1, 1);

    unsigned char a[16], b[16], c[16];
    Stub s1 = stub(good, yes, 2, 37);
    check(derive(&s1, 1, a) == 1, "distinct good RDRAND words are used");
    check(s1.tsc_reads > HASHKEY_TICK_EDGES * 2, "jitter is gathered even when RDRAND succeeds");
    Stub s2 = stub(good, yes, 2, 41);
    derive(&s2, 1, b);
    check(memcmp(a, b, 16) != 0, "same RDRAND words, different jitter: different keys");
    static const uint64_t other[] = { 0x1111222233334444ull, 0x5555666677778888ull };
    Stub s3 = stub(other, yes, 2, 37);
    derive(&s3, 1, c);
    check(memcmp(a, c, 16) != 0, "different RDRAND words, same jitter: different keys");
    check(memcmp(a, a + 8, 8) != 0, "the two key words differ");

    Stub stuck = stub(good, yes, 2, 37);
    stuck.ticks_every = 0;
    stuck.n = 2;
    unsigned char d[16];
    (void)derive(&stuck, 0, d);
    check(stuck.tsc_reads > HASHKEY_EDGE_GUARD, "a stuck tick counter ends at the guard bound");

    printf("HASHKEY: %d failed\n", failures);
    return failures ? 1 : 0;
}
