/* Exercise the kernel's journal installer against the sibling runtime's
 * actual sink, header, stream associations and replay reader. */
#include <assert.h>
#include <stdio.h>
#include "journal_replay.h"

static unsigned char tape[512 * 1024];
static size_t used;
static JournalFilter filter;
static size_t header;

static void append(const char *bytes, size_t len) {
    assert(len <= sizeof tape - used);
    memcpy(tape + used, bytes, len);
    used += len;
}

static void sink(const char *bytes, size_t len, void *ud) {
    (void)ud;
    journal_filter(&filter, bytes, len, append);
}

static void input(const char *record) {
    sink(record, strlen(record), NULL);
}

/* Prefix the invalid input with the writer's valid version header.
 * Otherwise a missing header could mask a decoder failure. */
static void reject_input(JournalInputs *active, const char *row, size_t len) {
    unsigned char journal[512];
    assert(header + len <= sizeof journal);
    memcpy(journal, tape, header);
    memcpy(journal + header, row, len);
    assert(!journal_install(journal, (int)(header + len), active));
}

static int calls;
static EigsValue *ticks(EigsValue *arg) {
    (void)arg;
    return eigs_value_new_int(42 + calls++);
}

int main(void) {
    EigsState *state = eigs_open();
    assert(state && journal_declare_kinds());
    input("L 0 50\nA 0 x=");
    input("I inside assignment\nS 0 start 0 0\n");
    assert(!used);

    assert(eigs_register_function("ticks", ticks) == 0);
    eigs_set_trace_sink(sink, NULL);
    header = used;
    assert(header && tape[0] == 'V');
    input("I ticks of []\n");
    EigsValue *v = eigs_eval_string("ticks of []");
    assert(v && eigs_value_as_num(v) == 42 && calls == 1);
    eigs_value_release(v);
    input("I first\\nsecond\\\\end\n");
    input("I last\n");
    v = eigs_value_new_buffer(16384);
    for (int i = 0; i < 16384; i++) eigs_value_buffer_set(v, i, 100000 + i);
    eigs_trace_record_nondet("vital_series", v);
    eigs_value_release(v);
    eigs_set_trace_sink(NULL, NULL);

    JournalInputs active = {0};
    assert(journal_install(tape, (int)used, &active));
    assert(active.count == 3);
    assert(!strcmp(active.lines[0], "ticks of []"));
    assert(!strcmp(active.lines[1], "first\nsecond\\end"));
    assert(!strcmp(active.lines[2], "last"));

    /* Neither a malformed input nor a runtime refusal may replace the
     * pending inputs or lose the recorded readings. */
    unsigned char bad[] = "V 0 obsolete\nI next\n";
    const char torn[] = "I good\nI cut";
    const char escape[] = "I wrong\\x\n";
    const char nul[] = "I a\0b\n";
    unsigned char missing[] = "I empty\n";
    assert(!journal_install(bad, sizeof bad - 1, &active));
    reject_input(&active, torn, sizeof torn - 1);
    reject_input(&active, escape, sizeof escape - 1);
    reject_input(&active, nul, sizeof nul - 1);
    assert(!journal_install(missing, sizeof missing - 1, &active));
    assert(active.count == 3 && !strcmp(active.lines[2], "last"));

    v = eigs_eval_string("ticks of []");
    assert(v && eigs_value_as_num(v) == 42 && calls == 1);
    eigs_value_release(v);
    assert(eigs_replay_take("vital_series", &v) && eigs_value_buffer_len(v) == 16384);
    for (int i = 0; i < 16384; i++) assert(eigs_value_buffer_get(v, i) == 100000 + i);
    eigs_value_release(v);
    assert(eigs_set_replay_tape(NULL, 0, 0));
    journal_clear(&active);
    eigs_close(state);
    puts("OK: journal replay separates REPL inputs and runtime records");
    return 0;
}
