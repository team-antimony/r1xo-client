/* Standalone host test for src/client/component/log_format.c.
 * Build: gcc -I src/client tests/test_log_format.c src/client/component/log_format.c -o test_log_format
 * Run with --emit to print sample structured lines for the cross-surface logging rig. */
#include "component/log_format.h"

#include <stdio.h>
#include <string.h>

static int failures;
static int checks;

static void expect_str(const char *what, const char *got, const char *want)
{
    checks++;
    if (strcmp(got, want) != 0) {
        failures++;
        fprintf(stderr, "FAIL %s\n  got : [%s]\n  want: [%s]\n", what, got, want);
    }
}

static void expect_int(const char *what, int got, int want)
{
    checks++;
    if (got != want) {
        failures++;
        fprintf(stderr, "FAIL %s: got %d want %d\n", what, got, want);
    }
}

static void test_roundtrip(void)
{
    char out[256];
    r1_log_parsed p;

    expect_int("format INFO len",
               r1_log_format_line(out, sizeof out, 12, 34, 56, 789, R1_LOG_INFO, "net", "connected (ok)"),
               (int)strlen("[12:34:56.789] [INFO ] [net] connected (ok)\n"));
    expect_str("format INFO", out, "[12:34:56.789] [INFO ] [net] connected (ok)\n");

    expect_int("parse INFO", r1_log_parse(out, strlen(out), &p), 1);
    expect_int("parse INFO level", p.level, R1_LOG_INFO);
    expect_int("parse INFO tag_offset", (int)p.tag_offset, 23);
    expect_int("parse INFO tag_len", (int)p.tag_len, 5);
    expect_int("parse INFO body_offset", (int)p.body_offset, 28);
    expect_str("parse INFO body", out + p.body_offset, " connected (ok)\n");

    expect_int("format ERROR",
               r1_log_format_line(out, sizeof out, 1, 2, 3, 4, R1_LOG_ERROR, "hook", "access fault"),
               (int)strlen("[01:02:03.004] [ERROR] [hook] access fault\n"));
    expect_int("parse ERROR", r1_log_parse(out, strlen(out), &p), 1);
    expect_int("parse ERROR level", p.level, R1_LOG_ERROR);
    expect_str("parse ERROR body", out + p.body_offset, " access fault\n");

    expect_int("format RAW",
               r1_log_format_raw(out, sizeof out, 5, 6, 7, 8, "  indented detail"),
               (int)strlen("[05:06:07.008] [     ]   indented detail\n"));
    expect_str("format RAW", out, "[05:06:07.008] [     ]   indented detail\n");
    expect_int("parse RAW", r1_log_parse(out, strlen(out), &p), 1);
    expect_int("parse RAW level", p.level, R1_LOG_RAW);
    expect_int("parse RAW no tag", (int)p.tag_len, 0);
    expect_int("parse RAW body_offset", (int)p.body_offset, 22);
    expect_str("parse RAW body", out + p.body_offset, "   indented detail\n");

    expect_int("format CMD",
               r1_log_format_raw(out, sizeof out, 5, 6, 7, 8, "> cx_logstats"),
               (int)strlen("[05:06:07.008] [CMD  ] > cx_logstats\n"));
    expect_str("format CMD", out, "[05:06:07.008] [CMD  ] > cx_logstats\n");
    expect_int("parse CMD", r1_log_parse(out, strlen(out), &p), 1);
    expect_int("parse CMD level", p.level, R1_LOG_CMD);
    expect_str("parse CMD body", out + p.body_offset, " > cx_logstats\n");
}

static void test_labels_and_malformed(void)
{
    char out[256];
    r1_log_parsed p;
    static const struct {
        int level;
        const char *label;
    } labels[] = {
        {R1_LOG_DEBUG, "DEBUG"}, {R1_LOG_INFO, "INFO "}, {R1_LOG_OK, "OK   "},
        {R1_LOG_WARN, "WARN "},  {R1_LOG_ERROR, "ERROR"}, {R1_LOG_CMD, "CMD  "},
        {R1_LOG_RAW, "     "},
    };
    size_t i;

    for (i = 0; i < sizeof labels / sizeof labels[0]; i++) {
        expect_str("label", r1_log_level_label(labels[i].level), labels[i].label);
        expect_int("label parse", r1_log_level_from_label(labels[i].label, 5), labels[i].level);
    }
    expect_int("unknown label", r1_log_level_from_label("BOGUS", 5), -1);

    expect_int("short line", r1_log_parse("[12:34:56.789] [INFO ]", 21, &p), 0);
    expect_int("bad timestamp", r1_log_parse("[12:34:XX.789] [INFO ] [net] x", 31, &p), 0);

    /* A 21-char tag is not a tag; the body starts at the separator space (offset 22). */
    expect_int("long tag parse",
               r1_log_parse("[12:00:00.000] [INFO ] [abcdefghijklmnopqrstu] x", 45, &p), 1);
    expect_int("long tag ignored", (int)p.tag_len, 0);
    expect_int("long tag body_offset", (int)p.body_offset, 22);

    /* Truncation must still NUL-terminate and report the capped length. */
    expect_int("truncated len",
               r1_log_format_line(out, 16, 12, 0, 0, 0, R1_LOG_INFO, "net", "message"),
               15);
    expect_str("truncated text", out, "[12:00:00.000] ");
    (void)strlen(out);
}

static void test_inference(void)
{
    char tag[24];
    const char *body;

    struct {
        const char *raw;
        const char *tag;
        const char *body;
        int level;
    } cases[] = {
        {"r1xo: net: connected (peer)", "net", "connected (peer)", R1_LOG_OK},
        {"r1xo: Net: ready on 127.0.0.1:20810", "net", "ready on 127.0.0.1:20810", R1_LOG_OK},
        {"r1xo: hook: access fault at 0x1234", "hook", "access fault at 0x1234", R1_LOG_ERROR},
        {"r1xo: fs: file not found", "fs", "file not found", R1_LOG_WARN},
        {"r1xo: mod: mismatch in table", "mod", "mismatch in table", R1_LOG_WARN},
        {"r1xo: just an info line", "r1xo", "just an info line", R1_LOG_INFO},
        {"r1-mod: fs: mounted", "fs", "mounted", R1_LOG_INFO},
        {"> cx_logstats", "r1xo", "> cx_logstats", R1_LOG_RAW},
        {"usage: cx_test", "r1xo", "usage: cx_test", R1_LOG_RAW},
        {"http://example.invalid/x", "r1xo", "http://example.invalid/x", R1_LOG_INFO},
    };
    size_t i;

    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char what[64];
        r1_log_extract_tag_and_body(cases[i].raw, tag, sizeof tag, &body);
        snprintf(what, sizeof what, "tag[%zu]", i);
        expect_str(what, tag, cases[i].tag);
        snprintf(what, sizeof what, "body[%zu]", i);
        expect_str(what, body, cases[i].body);
        snprintf(what, sizeof what, "level[%zu]", i);
        expect_int(what, r1_log_infer_level(cases[i].raw, body), cases[i].level);
    }
}

static void emit_samples(void)
{
    static const char *raws[] = {
        "r1xo: net: connected (127.0.0.1:20810)",
        "r1xo: fs: file not found",
        "r1xo: hook: access fault at 0x1234",
        "r1xo: just an info line",
        "> cx_logstats",
        "  indented detail",
    };
    size_t i;
    for (i = 0; i < sizeof raws / sizeof raws[0]; i++) {
        char tag[24], out[512];
        const char *body;
        int lvl;
        r1_log_extract_tag_and_body(raws[i], tag, sizeof tag, &body);
        lvl = r1_log_infer_level(raws[i], body);
        if (lvl == R1_LOG_RAW)
            r1_log_format_raw(out, sizeof out, 9, 8, 7, 6, raws[i]);
        else
            r1_log_format_line(out, sizeof out, 9, 8, 7, 6, lvl, tag, body);
        fputs(out, stdout);
    }
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--emit")) {
        emit_samples();
        return 0;
    }
    test_roundtrip();
    test_labels_and_malformed();
    test_inference();
    if (failures) {
        fprintf(stderr, "client log_format: %d/%d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("client log_format: %d checks passed\n", checks);
    return 0;
}
