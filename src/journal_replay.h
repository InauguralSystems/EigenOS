#ifndef EIGENOS_JOURNAL_REPLAY_H
#define EIGENOS_JOURNAL_REPLAY_H

#include <stdlib.h>
#include <string.h>
#include "eigs_embed.h"

/* Keep stream associations and framed continuations with the readings.
 * Only I is local to the REPL. */
typedef struct {
    int in_line;
    int keep;
} JournalFilter;

static void journal_filter(JournalFilter *state, const char *bytes, size_t len,
                           void (*append)(const char *, size_t)) {
    size_t run = 0;
    for (size_t i = 0; i < len; i++) {
        if (!state->in_line) {
            char c = bytes[i];
            int keep = (c == 'I' || c == 'V' || c == 'B' || c == 'N' || c == 'C');
            if (keep != state->keep) {
                if (state->keep && i > run) append(bytes + run, i - run);
                run = i;
                state->keep = keep;
            }
        }
        state->in_line = (bytes[i] != '\n');
    }
    if (state->keep && len > run) append(bytes + run, len - run);
}

/* The runtime already owns gfx_ticks and net_recv. Declare every
 * additional name the HAL records before the first replay take. */
static int journal_declare_kinds(void) {
    static const char *const numeric[] = {
        "heap_used", "heap_mapped", "mem_free_pages", "ticks", "cpu_margin",
        "irq_read", "irq_dropped", "kbd_take", "mouse_x", "mouse_y", "mouse_buttons"
    };
    for (size_t i = 0; i < sizeof numeric / sizeof numeric[0]; i++)
        if (!eigs_trace_declare_kind(numeric[i], EIGS_KIND(EIGS_TYPE_NUM))) return 0;
    return eigs_trace_declare_kind("vital_at", EIGS_KIND(EIGS_TYPE_NUM) | EIGS_KIND(EIGS_TYPE_NULL))
        && eigs_trace_declare_kind("vital_series", EIGS_KIND(EIGS_TYPE_BUFFER))
        && eigs_trace_declare_kind("history_span", EIGS_KIND(EIGS_TYPE_LIST));
}

typedef struct {
    char **lines;
    int count;
} JournalInputs;

static void journal_clear(JournalInputs *inputs) {
    for (int i = 0; i < inputs->count; i++) free(inputs->lines[i]);
    free(inputs->lines);
    *inputs = (JournalInputs){0};
}

/* Decode exactly the escapes emitted by jrn_record_input. A damaged
 * command must never turn into a different command at the REPL. */
static char *journal_source(const unsigned char *s, int n) {
    if (!n) return NULL;
    char *out = malloc((size_t)n + 1);
    if (!out) return NULL;
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (!s[i]) goto bad;
        if (s[i] == '\\') {
            if (++i == n || (s[i] != 'n' && s[i] != '\\')) goto bad;
            out[o++] = (s[i] == 'n') ? '\n' : '\\';
        } else out[o++] = s[i];
    }
    out[o] = 0;
    return out;
bad:
    free(out);
    return NULL;
}

/* Separate EigenOS's I records from the runtime's tape. Compact all
 * other records in the staging buffer byte for byte, including unknown
 * kinds, so the runtime can apply its own format checks. It copies the
 * tape on success. Only then replace the matching REPL input queue. */
static int journal_install(unsigned char *tape, int n, JournalInputs *active) {
    JournalInputs next = {0};
    int cap = 0, kept = 0;
    for (int i = 0; i < n; ) {
        int e = i;
        while (e < n && tape[e] != '\n') e++;
        if (e == n) goto reject;
        if (tape[i] == 'I') {
            if (e - i < 3 || tape[i + 1] != ' ') goto reject;
            if (next.count == cap) {
                cap = cap ? cap * 2 : 8;
                char **lines = realloc(next.lines, (size_t)cap * sizeof(*lines));
                if (!lines) goto reject;
                next.lines = lines;
            }
            char *src = journal_source(tape + i + 2, e - i - 2);
            if (!src) goto reject;
            next.lines[next.count++] = src;
        } else {
            int len = e + 1 - i;
            if (kept != i) memmove(tape + kept, tape + i, (size_t)len);
            kept += len;
        }
        i = e + 1;
    }
    if (!kept || !eigs_set_replay_tape((const char *)tape, (size_t)kept, 0))
        goto reject;
    journal_clear(active);
    *active = next;
    return 1;
reject:
    journal_clear(&next);
    return 0;
}

#endif
