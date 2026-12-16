/* hashkey.h -- derive the runtime's 128-bit hash key (EigenScript#3112).
 *
 * EigenScript keys dict, module-namespace and environment hashes with one
 * key per process; its freestanding profile takes that key from the host
 * (eigs_set_hash_key). This header is the whole derivation, kept free of
 * hardware so tools/hashkey_test.c can drive it on the host with stubs.
 *
 *   1. RDRAND, when the caller has it: two 64-bit words. A word is rejected
 *      when the carry flag is clear, when it is all zeros or all ones, or
 *      when it equals the previous value RDRAND returned (some parts have
 *      shipped an RDRAND that reports success with a constant). Up to ten
 *      tries per word; if either word cannot be had, no RDRAND output is
 *      used at all.
 *   2. Jitter, ALWAYS: TSC samples taken while waiting for PIT tick edges,
 *      so the key never rests on RDRAND alone.
 *   3. SipHash-2-4 under two fixed domain keys compresses everything
 *      gathered (RDRAND words if accepted, then the jitter samples) into the
 *      two key words.
 *
 * Returns 1 when accepted RDRAND output went into the key, 0 when the key
 * came from jitter alone. */
#ifndef EIGENOS_HASHKEY_H
#define EIGENOS_HASHKEY_H

#include <stdint.h>
#include <string.h>

typedef struct {
    /* One RDRAND attempt: returns the carry flag, writes the value. NULL
     * when the CPU has no RDRAND. */
    int (*rdrand)(uint64_t *out, void *ud);
    uint64_t (*tsc)(void *ud);
    uint64_t (*ticks)(void *ud);
    void *ud;
} HashKeySource;

#define HASHKEY_RDRAND_TRIES 10
#define HASHKEY_TICK_EDGES 4
#ifndef HASHKEY_EDGE_GUARD
#define HASHKEY_EDGE_GUARD 200000000ull   /* a dead PIT ends the wait */
#endif

static inline uint64_t hashkey_rotl(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }

static inline void hashkey_round(uint64_t v[4]) {
    v[0] += v[1]; v[1] = hashkey_rotl(v[1], 13) ^ v[0]; v[0] = hashkey_rotl(v[0], 32);
    v[2] += v[3]; v[3] = hashkey_rotl(v[3], 16) ^ v[2];
    v[0] += v[3]; v[3] = hashkey_rotl(v[3], 21) ^ v[0];
    v[2] += v[1]; v[1] = hashkey_rotl(v[1], 17) ^ v[2]; v[2] = hashkey_rotl(v[2], 32);
}

/* SipHash-2-4 over whole 64-bit words (the length goes in the final word). */
static inline uint64_t hashkey_sip(uint64_t k0, uint64_t k1, const uint64_t *m, int n) {
    uint64_t v[4] = { k0 ^ 0x736f6d6570736575ull, k1 ^ 0x646f72616e646f6dull,
                      k0 ^ 0x6c7967656e657261ull, k1 ^ 0x7465646279746573ull };
    for (int i = 0; i <= n; i++) {
        uint64_t w = i < n ? m[i] : (uint64_t)n * 8u << 56;
        v[3] ^= w; hashkey_round(v); hashkey_round(v); v[0] ^= w;
    }
    v[2] ^= 0xff;
    for (int i = 0; i < 4; i++) hashkey_round(v);
    return v[0] ^ v[1] ^ v[2] ^ v[3];
}

static inline int hashkey_rdrand_word(const HashKeySource *s, uint64_t *prev, int *have_prev,
                                      uint64_t *out) {
    for (int t = 0; t < HASHKEY_RDRAND_TRIES; t++) {
        uint64_t v = 0;
        int carry = s->rdrand(&v, s->ud);
        if (!carry) continue;
        int repeat = *have_prev && v == *prev;
        *prev = v;
        *have_prev = 1;
        if (v == 0 || v == ~0ull || repeat) continue;
        *out = v;
        return 1;
    }
    return 0;
}

static inline int hashkey_derive(const HashKeySource *s, unsigned char key[16]) {
    uint64_t m[2 + 2 * HASHKEY_TICK_EDGES + 1];
    int n = 0, used_rdrand = 0;
    if (s->rdrand) {
        uint64_t prev = 0, w0, w1;
        int have_prev = 0;
        if (hashkey_rdrand_word(s, &prev, &have_prev, &w0) &&
            hashkey_rdrand_word(s, &prev, &have_prev, &w1)) {
            m[n++] = w0;
            m[n++] = w1;
            used_rdrand = 1;
        }
    }
    /* Jitter always: per tick edge, the TSC when the edge arrives and a fold
     * of every TSC read while waiting for it. */
    for (int e = 0; e < HASHKEY_TICK_EDGES; e++) {
        uint64_t t0 = s->ticks(s->ud), fold = s->tsc(s->ud), guard = 0;
        while (s->ticks(s->ud) == t0 && guard++ < HASHKEY_EDGE_GUARD)
            fold = hashkey_rotl(fold, 7) ^ s->tsc(s->ud);
        m[n++] = s->tsc(s->ud);
        m[n++] = fold ^ guard;
    }
    m[n++] = (uint64_t)used_rdrand;
    uint64_t k[2] = {
        hashkey_sip(0x3112a5a5c0dec0deull, 0x6b65792d776f7264ull, m, n),
        hashkey_sip(0x5a5a31120dec0dedull, 0x776f72642d6b6579ull, m, n),
    };
    memcpy(key, k, 16);
    memset(m, 0, sizeof m);
    return used_rdrand;
}

#endif
