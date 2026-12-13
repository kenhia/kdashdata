/**
 * @file test_feed.c
 * The counted readers' failure path, which until sprint 016 nothing could
 * reach.
 *
 * `kdash_services()`, `kdash_apttemps()` and `kdash_claude_sessions()` all
 * SCAN for keys and then read each one, so they can lose the endpoint half way
 * through a list. Their contract for that (kdash_feed.h) is:
 *
 *   -1 means the read did not complete. `out` is zeroed and `*skipped` is 0,
 *   and NEITHER carries information. A non-negative return is a COMPLETE list.
 *
 * Triggering it against a real Redis means dropping the endpoint BETWEEN a
 * SCAN and a per-key GET, on a server three dashboards read. So these tests
 * swap the unit's I/O seam (src/kdash_feed_internal.h) for a fake that answers
 * from a table and fails the Nth read on demand. No Redis, no socket, no
 * clock -- the same budget as every other suite here.
 *
 * What is actually being pinned is the difference between the two ways a read
 * can come back empty, which is the whole reason the contract exists: an
 * UNAVAIL mid-list is a DROP (-1, nothing), and an ABSENT mid-list is a
 * SKIP (a shorter complete list, counted). A reader that confused them would
 * render missing rows as services that are not running.
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "kdash/kdash_feed.h"
#include "kdash_feed_internal.h"

/* ---- the fake endpoint --------------------------------------------------- */

#define FAKE_KEYS_MAX 8

static struct {
    const char *keys[FAKE_KEYS_MAX]; /* what SCAN discovers; NULL-terminated */
    bool scan_ok;                    /* false: the SCAN itself did not finish */
    int fail_at;                     /* 1-based read that reports UNAVAIL     */
    int absent_at;                   /* 1-based read that reports ABSENT      */
    const char *value;               /* what get_string hands back            */
    const char *const *hfields;      /* get_hash's flat field,value,... list  */
    int reads;                       /* per-key reads that arrived            */
    char last_key[64];               /* the key get_string was last asked for */
} fake;

static void arm(const char *const *keys, int fail_at, int absent_at) {
    memset(&fake, 0, sizeof(fake));
    fake.scan_ok = true;
    fake.fail_at = fail_at;
    fake.absent_at = absent_at;
    for (int i = 0; keys && keys[i] && i < FAKE_KEYS_MAX; i++)
        fake.keys[i] = keys[i];
}

static bool fake_scan(kdash_conn_t *c, const char *match,
                      kdash_scan_visit_fn visit, void *ctx) {
    (void)c;
    (void)match;
    if (!fake.scan_ok)
        return false;
    for (int i = 0; i < FAKE_KEYS_MAX && fake.keys[i]; i++)
        if (!visit(fake.keys[i], strlen(fake.keys[i]), ctx))
            break;
    return true;
}

/* The Nth read, and what it does to it. This one function is the harness. */
static kdash_status_t fake_next(void) {
    fake.reads++;
    if (fake.fail_at == fake.reads)
        return KDASH_UNAVAIL;
    if (fake.absent_at == fake.reads)
        return KDASH_ABSENT;
    return KDASH_OK;
}

static redisReply *bulk(const char *s) {
    redisReply *r = calloc(1, sizeof(*r));
    r->type = REDIS_REPLY_STRING;
    r->str = strdup(s);
    r->len = strlen(s);
    return r;
}

static kdash_status_t fake_get_string(kdash_conn_t *c, const char *key,
                                      redisReply **out) {
    (void)c;
    snprintf(fake.last_key, sizeof(fake.last_key), "%s", key);
    *out = NULL;
    kdash_status_t st = fake_next();
    if (st != KDASH_OK)
        return st;
    *out = bulk(fake.value);
    return KDASH_OK;
}

static kdash_status_t fake_get_hash(kdash_conn_t *c, const char *key,
                                    redisReply **out) {
    (void)c;
    (void)key;
    *out = NULL;
    kdash_status_t st = fake_next();
    if (st != KDASH_OK)
        return st;

    size_t n = 0;
    while (fake.hfields[n])
        n++;
    redisReply *r = calloc(1, sizeof(*r));
    r->type = REDIS_REPLY_ARRAY;
    r->elements = n;
    r->element = calloc(n ? n : 1, sizeof(*r->element));
    for (size_t i = 0; i < n; i++)
        r->element[i] = bulk(fake.hfields[i]);
    *out = r;
    return KDASH_OK;
}

/* The seam's fourth member earns itself here: the fake allocates with plain
 * malloc and frees the same way, instead of depending on hiredis' allocator
 * happening to be the one `freeReplyObject` uses. */
static void fake_free_reply(void *reply) {
    redisReply *r = reply;
    if (!r)
        return;
    if (r->type == REDIS_REPLY_ARRAY) {
        for (size_t i = 0; i < r->elements; i++)
            fake_free_reply(r->element[i]);
        free(r->element);
    } else {
        free(r->str);
    }
    free(r);
}

static const kdash_feed_io_t FAKE_IO = {
    .scan_keys = fake_scan,
    .get_string = fake_get_string,
    .get_hash = fake_get_hash,
    .free_reply = fake_free_reply,
};

/* ---- fixtures ------------------------------------------------------------ */

#define SERVICE_JSON  "{\"state\":\"ok\",\"text\":\"up\",\"ts\":1756000000}"
#define APTTEMPS_JSON "{\"temp_f\":71.5,\"humidity_pct\":40,\"ts\":1756000000}"
#define HEALTH_JSON   "{\"hostname\":\"kai\",\"last_seen_ts\":1756000000}"
#define KORG_PULSE_JSON                                                        \
    "{\"ts\":1794617100,\"expected_refresh_s\":60,\"open\":3,\"projects\":1,"  \
    "\"awaiting\":0,\"active\":0,\"queued\":0,\"other_open\":0,"               \
    "\"by_project\":[{\"name\":\"korg\",\"open\":3}],\"history\":[]}"
#define KLAMS_DOWN_JSON                                                        \
    "{\"ts\":1794617160,\"expected_refresh_s\":60,\"health\":\"down\","        \
    "\"version\":null,\"uptime_s\":null,\"knowledge\":null,\"facts\":null,"    \
    "\"events\":null,\"scanners\":[],\"subsystems\":[],\"queue_depth\":null,"  \
    "\"queue_capacity\":null,\"backup_at\":null,\"new_per_day\":[]}"
#define AGENTS_JSON                                                            \
    "{\"ts\":1794700000,\"expected_refresh_s\":60,\"window_s\":86400,"        \
    "\"bars\":[{\"id\":\"ov1\",\"host\":\"cleo\",\"name\":\"overseer\","     \
    "\"start\":1794690000,\"end\":1794700000,\"state\":\"working\","        \
    "\"shipped\":false,\"overseer\":true}]}"
#define CALENDAR_JSON                                                          \
    "{\"ts\":1794643200,\"expected_refresh_s\":3600,"                         \
    "\"from\":\"2026-11-01\",\"to\":\"2027-02-12\",\"days\":["               \
    "{\"date\":\"2027-01-20\",\"off\":true,\"special\":\"Sam's birthday\"}]}"

#define SIGNAL_JSON                                                            \
    "{\"ts\":1797142232.8,\"expected_refresh_s\":15,\"title\":\"Quiet\","   \
    "\"accent\":\"#29e0e6\",\"act\":\"\",\"waiting\":0,"                   \
    "\"headline\":{\"label\":\"\",\"value\":\"\",\"note\":\"\"},"          \
    "\"gauge\":null,\"log\":null,\"scene\":{\"id\":\"q\",\"redraw_ms\":250," \
    "\"layers\":[{\"rings\":[{\"c\":\"#29e0e6\",\"w\":2,\"x\":0,\"y\":0,"  \
    "\"r\":11}]}]}}"

/* The signal panel is ~90 KB: static, never on the stack. */
static kdash_signal_panel_t sig;

/* src/kdash_feed.c's VALUE_MAX, which is private to that unit. A record at
 * every cap must come in under it, or the reader would truncate a live feed
 * into invalid JSON and call it ABSENT. */
#define FEED_VALUE_MAX 131072

static const char *const SERVICE_KEYS[] = {
    "kpidash:services:alpha:kai",
    "kpidash:services:bravo:kai",
    "kpidash:services:charlie:kai",
    NULL,
};
static const char *const ZONE_KEYS[] = {
    "kpidash:apttemps:office",
    "kpidash:apttemps:bedroom",
    "kpidash:apttemps:kitchen",
    NULL,
};
static const char *const SESSION_KEYS[] = {
    "claude:session:kai:aaa",
    "claude:session:kai:bbb",
    "claude:session:kai:ccc",
    NULL,
};
static const char *const SESSION_HASH[] = {
    "status", "working", "ts", "1756000000", NULL,
};

/* Poison rather than zero, so "out is zeroed" is an assertion about what the
 * reader DID and not about what the buffer happened to hold. */
#define POISON 0xA5

static bool all_zero(const void *p, size_t n) {
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++)
        if (b[i])
            return false;
    return true;
}

int main(void) {
    /* The seam defaults to the real thing with nothing called, which is what
     * keeps a consumer that never hears of it on hiredis. */
    CHECK(kdash_feed_io() == kdash_feed_io_real(),
          "the real I/O is installed at load, with no initialisation call");

    kdash_conn_t *c = kdash_conn_new(NULL); /* allocates; never connects */
    CHECK(c != NULL, "handle allocated");
    if (!c)
        return TEST_RESULT();

    kdash_feed_set_io(&FAKE_IO);
    CHECK(kdash_feed_io() == &FAKE_IO, "the fake is installed");

    /* ---- kdash_services ---- */

    kdash_service_t svcs[4];
    int skipped;

    fake.value = SERVICE_JSON;
    arm(SERVICE_KEYS, 0, 0);
    fake.value = SERVICE_JSON;
    memset(svcs, POISON, sizeof(svcs));
    skipped = -7;
    CHECK(kdash_services(c, svcs, 4, &skipped) == 3, "three keys, three rows");
    CHECK(skipped == 0, "nothing skipped on a clean pass");
    CHECK(strcmp(svcs[0].name, "alpha") == 0 && strcmp(svcs[0].host, "kai") == 0,
          "identity comes from the key");
    CHECK(svcs[0].state == KDASH_SVC_OK, "payload parsed");

    /* The whole point: the endpoint goes away on the LAST of three reads. */
    arm(SERVICE_KEYS, 3, 0);
    fake.value = SERVICE_JSON;
    memset(svcs, POISON, sizeof(svcs));
    skipped = -7;
    CHECK(kdash_services(c, svcs, 4, &skipped) == -1,
          "a mid-list drop is -1, never the two rows already gathered");
    CHECK(skipped == 0, "*skipped carries no information after a drop");
    CHECK(all_zero(svcs, sizeof(svcs)),
          "out is zeroed across the caller's whole buffer, not just the rows read");

    /* ...and on the FIRST, where there is nothing gathered to hand back. */
    arm(SERVICE_KEYS, 1, 0);
    fake.value = SERVICE_JSON;
    memset(svcs, POISON, sizeof(svcs));
    skipped = -7;
    CHECK(kdash_services(c, svcs, 4, &skipped) == -1, "a drop on the first read is -1");
    CHECK(skipped == 0 && all_zero(svcs, sizeof(svcs)), "and leaves the same state");

    /* The control that gives the -1 its meaning: an ABSENT key mid-list is a
     * key that raced with an expiry, which is a SKIP and a complete list. */
    arm(SERVICE_KEYS, 0, 2);
    fake.value = SERVICE_JSON;
    memset(svcs, POISON, sizeof(svcs));
    skipped = -7;
    CHECK(kdash_services(c, svcs, 4, &skipped) == 2,
          "an absent key mid-list shortens the list; it does not drop it");
    CHECK(skipped == 1, "and is counted");

    /* The SCAN itself failing is the other half of the same contract. */
    arm(SERVICE_KEYS, 0, 0);
    fake.value = SERVICE_JSON;
    fake.scan_ok = false;
    memset(svcs, POISON, sizeof(svcs));
    skipped = -7;
    CHECK(kdash_services(c, svcs, 4, &skipped) == -1, "a failed SCAN is -1");
    CHECK(skipped == 0, "*skipped is 0 after a failed SCAN");
    CHECK(all_zero(svcs, sizeof(svcs)), "and out is zeroed (repaired in sprint 016)");

    /* A grammar rejection never reaches a GET, so it cannot be a drop. */
    static const char *const MIXED_KEYS[] = {
        "kpidash:services:alpha:kai",
        "kpidash:services:too:many:segments",
        "kpidash:services:bravo:kai",
        NULL,
    };
    arm(MIXED_KEYS, 0, 0);
    fake.value = SERVICE_JSON;
    memset(svcs, POISON, sizeof(svcs));
    skipped = -7;
    CHECK(kdash_services(c, svcs, 4, &skipped) == 2, "the bad key is skipped at the choke point");
    CHECK(skipped == 1 && fake.reads == 2, "and never reached a GET");

    /* ---- kdash_apttemps ---- */

    kdash_apttemps_t zones[4];
    arm(ZONE_KEYS, 0, 0);
    fake.value = APTTEMPS_JSON;
    memset(zones, POISON, sizeof(zones));
    skipped = -7;
    CHECK(kdash_apttemps(c, zones, 4, &skipped) == 3, "three zones");
    CHECK(skipped == 0 && strcmp(zones[0].zone, "office") == 0, "zone from the key");

    arm(ZONE_KEYS, 2, 0);
    fake.value = APTTEMPS_JSON;
    memset(zones, POISON, sizeof(zones));
    skipped = -7;
    CHECK(kdash_apttemps(c, zones, 4, &skipped) == -1, "apttemps drops the same way");
    CHECK(skipped == 0 && all_zero(zones, sizeof(zones)), "and zeroes the same way");

    arm(ZONE_KEYS, 0, 0);
    fake.value = APTTEMPS_JSON;
    fake.scan_ok = false;
    memset(zones, POISON, sizeof(zones));
    skipped = -7;
    CHECK(kdash_apttemps(c, zones, 4, &skipped) == -1, "a failed SCAN is -1");
    CHECK(skipped == 0 && all_zero(zones, sizeof(zones)), "with out zeroed");

    /* ---- kdash_claude_sessions (HGETALL, not GET) ---- */

    kdash_claude_session_t sessions[4];
    arm(SESSION_KEYS, 0, 0);
    fake.hfields = SESSION_HASH;
    memset(sessions, POISON, sizeof(sessions));
    skipped = -7;
    CHECK(kdash_claude_sessions(c, sessions, 4, &skipped) == 3, "three sessions");
    CHECK(skipped == 0, "nothing skipped");
    CHECK(strcmp(sessions[0].host, "kai") == 0 && strcmp(sessions[0].sid, "aaa") == 0,
          "host and sid from the key");
    CHECK(sessions[0].status == KDASH_CLAUDE_WORKING, "hash parsed");

    arm(SESSION_KEYS, 2, 0);
    fake.hfields = SESSION_HASH;
    memset(sessions, POISON, sizeof(sessions));
    skipped = -7;
    CHECK(kdash_claude_sessions(c, sessions, 4, &skipped) == -1,
          "a mid-list HGETALL drop is -1");
    CHECK(skipped == 0, "*skipped carries nothing");
    CHECK(all_zero(sessions, sizeof(sessions)), "out zeroed");

    /* This reader parses each key straight into `out` as the SCAN yields it,
     * so a failed SCAN is the one that would otherwise leave rows carrying a
     * host and a sid and no payload. */
    arm(SESSION_KEYS, 0, 0);
    fake.hfields = SESSION_HASH;
    fake.scan_ok = false;
    memset(sessions, POISON, sizeof(sessions));
    skipped = -7;
    CHECK(kdash_claude_sessions(c, sessions, 4, &skipped) == -1, "a failed SCAN is -1");
    CHECK(skipped == 0 && all_zero(sessions, sizeof(sessions)),
          "and leaves no half-built row behind (repaired in sprint 016)");

    /* ---- the single-key readers ---- */
    /*
     * The counted rule is vacuous for these, but the distinction underneath it
     * is not: a dead socket must surface as KDASH_UNAVAIL and never as
     * KDASH_ABSENT, because to a panel those mean opposite things.
     */
    kdash_health_t health;
    arm(NULL, 0, 0);
    fake.value = HEALTH_JSON;
    memset(&health, POISON, sizeof(health));
    CHECK(kdash_health(c, "kai", &health) == KDASH_OK, "health reads");
    CHECK(strcmp(health.hostname, "kai") == 0, "and parses");

    arm(NULL, 1, 0);
    fake.value = HEALTH_JSON;
    memset(&health, POISON, sizeof(health));
    CHECK(kdash_health(c, "kai", &health) == KDASH_UNAVAIL,
          "an unreachable endpoint is UNAVAIL, not ABSENT");
    CHECK(all_zero(&health, sizeof(health)), "and out is zeroed");

    arm(NULL, 0, 1);
    fake.value = HEALTH_JSON;
    memset(&health, POISON, sizeof(health));
    CHECK(kdash_health(c, "kai", &health) == KDASH_ABSENT,
          "a missing key is ABSENT, which is a different thing to say");

    /* ---- the status feeds (CD-28): one fixed key, one GET ---- */

    kdash_korg_pulse_t pulse;
    arm(NULL, 0, 0);
    fake.value = KORG_PULSE_JSON;
    memset(&pulse, POISON, sizeof(pulse));
    CHECK(kdash_korg_pulse(c, &pulse) == KDASH_OK, "korg pulse reads");
    CHECK(pulse.open == 3 && pulse.by_project_count == 1, "and parses");

    arm(NULL, 1, 0);
    fake.value = KORG_PULSE_JSON;
    memset(&pulse, POISON, sizeof(pulse));
    CHECK(kdash_korg_pulse(c, &pulse) == KDASH_UNAVAIL,
          "korg pulse: an unreachable endpoint is UNAVAIL");
    CHECK(all_zero(&pulse, sizeof(pulse)), "and out is zeroed");

    arm(NULL, 0, 1);
    fake.value = KORG_PULSE_JSON;
    memset(&pulse, POISON, sizeof(pulse));
    CHECK(kdash_korg_pulse(c, &pulse) == KDASH_ABSENT,
          "korg pulse: no publisher yet is ABSENT");
    CHECK(all_zero(&pulse, sizeof(pulse)), "and out is zeroed");

    arm(NULL, 0, 0);
    fake.value = "{\"ts\":1,\"open\":3}";
    memset(&pulse, POISON, sizeof(pulse));
    CHECK(kdash_korg_pulse(c, &pulse) == KDASH_ABSENT,
          "a schema-invalid record is ABSENT, never half a card");
    CHECK(all_zero(&pulse, sizeof(pulse)), "and out is zeroed");

    /* The largest record the schema allows — every cap full, every name at
     * its 47-char limit, counts at seven digits — must fit VALUE_MAX, or the
     * reader would truncate it into invalid JSON and call a live feed ABSENT. */
    {
        static char big[16384];
        int n = snprintf(big, sizeof(big),
                         "{\"ts\":1794617100.123456,\"expected_refresh_s\":86400,"
                         "\"open\":9999999,\"projects\":9999999,"
                         "\"awaiting\":9999999,\"active\":9999999,"
                         "\"queued\":9999999,\"other_open\":9999999,"
                         "\"by_project\":[");
        for (int i = 0; i < KDASH_KORG_PROJECTS_MAX; i++)
            n += snprintf(big + n, sizeof(big) - n,
                          "%s{\"name\":\"%02d%s\",\"open\":9999999}", i ? "," : "",
                          i, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        n += snprintf(big + n, sizeof(big) - n, "],\"history\":[");
        for (int d = 0; d < KDASH_KORG_HISTORY_MAX; d++)
            n += snprintf(big + n, sizeof(big) - n,
                          "%s{\"date\":\"2026-11-%02d\",\"open\":9999999}",
                          d ? "," : "", d + 1);
        n += snprintf(big + n, sizeof(big) - n, "]}");
        CHECK(n < FEED_VALUE_MAX,
              "a full-cap korg pulse is %d bytes, under VALUE_MAX", n);

        arm(NULL, 0, 0);
        fake.value = big;
        memset(&pulse, POISON, sizeof(pulse));
        CHECK(kdash_korg_pulse(c, &pulse) == KDASH_OK, "and reads whole");
        CHECK(pulse.by_project_count == KDASH_KORG_PROJECTS_MAX &&
                  !pulse.by_project_truncated &&
                  pulse.history_count == KDASH_KORG_HISTORY_MAX,
              "with every entry");
    }

    kdash_klams_status_t klams;
    arm(NULL, 0, 0);
    fake.value = KLAMS_DOWN_JSON;
    memset(&klams, POISON, sizeof(klams));
    CHECK(kdash_klams_status(c, &klams) == KDASH_OK, "klams status reads");
    CHECK(klams.health == KDASH_KLAMS_DOWN && klams.knowledge == KDASH_COUNT_NULL,
          "a down record is a reading, not an absence");

    arm(NULL, 1, 0);
    fake.value = KLAMS_DOWN_JSON;
    memset(&klams, POISON, sizeof(klams));
    CHECK(kdash_klams_status(c, &klams) == KDASH_UNAVAIL,
          "klams status: an unreachable endpoint is UNAVAIL");
    CHECK(all_zero(&klams, sizeof(klams)), "and out is zeroed");

    arm(NULL, 0, 1);
    fake.value = KLAMS_DOWN_JSON;
    memset(&klams, POISON, sizeof(klams));
    CHECK(kdash_klams_status(c, &klams) == KDASH_ABSENT,
          "klams status: no publisher yet is ABSENT");
    CHECK(all_zero(&klams, sizeof(klams)), "and out is zeroed");

    /* ---- kdash:calendar (CD-30): one fixed key, one GET ---- */

    kdash_calendar_t cal;
    arm(NULL, 0, 0);
    fake.value = CALENDAR_JSON;
    memset(&cal, POISON, sizeof(cal));
    CHECK(kdash_calendar(c, &cal) == KDASH_OK, "calendar reads");
    CHECK(strcmp(fake.last_key, "kdash:calendar") == 0,
          "from kdash:calendar, got \"%s\"", fake.last_key);
    CHECK(cal.days_count == 1 && cal.days[0].off &&
              kdash_calendar_covers(&cal, "2026-11-14"),
          "and parses");

    arm(NULL, 1, 0);
    fake.value = CALENDAR_JSON;
    memset(&cal, POISON, sizeof(cal));
    CHECK(kdash_calendar(c, &cal) == KDASH_UNAVAIL,
          "calendar: an unreachable endpoint is UNAVAIL");
    CHECK(all_zero(&cal, sizeof(cal)), "and out is zeroed");

    arm(NULL, 0, 1);
    fake.value = CALENDAR_JSON;
    memset(&cal, POISON, sizeof(cal));
    CHECK(kdash_calendar(c, &cal) == KDASH_ABSENT,
          "calendar: no publisher yet is ABSENT");
    CHECK(all_zero(&cal, sizeof(cal)), "and out is zeroed");

    arm(NULL, 0, 0);
    fake.value = "{\"ts\":1,\"expected_refresh_s\":3600,\"days\":[]}";
    memset(&cal, POISON, sizeof(cal));
    CHECK(kdash_calendar(c, &cal) == KDASH_ABSENT,
          "a calendar with no window is ABSENT, never an all-untagged month");
    CHECK(all_zero(&cal, sizeof(cal)), "and out is zeroed");

    /* The largest calendar the schema allows: 64 entries, every string at its
     * bound, the widest `ts` and cadence, and since sprint 034 16 ranges whose
     * labels are 31 astral characters written as `\u` escape pairs. It was
     * the reason VALUE_MAX rose to 16 KB (CD-30); kdash:agents is now the
     * larger (below). */
    {
        static char big[32768];
        int n = snprintf(big, sizeof(big),
                         "{\"ts\":1794643200.123456,\"expected_refresh_s\":86400,"
                         "\"from\":\"2026-01-01\",\"to\":\"2026-12-31\","
                         "\"days\":[");
        for (int i = 0; i < KDASH_CALENDAR_DAYS_MAX; i++)
            n += snprintf(big + n, sizeof(big) - n,
                          "%s{\"date\":\"2026-%02d-%02d\",\"off\":false,"
                          "\"holiday\":\"%s\",\"special\":\"%s\","
                          "\"short\":\"%s\"}",
                          i ? "," : "", 1 + i / 28, 1 + i % 28,
                          "hhhhhhhhhhhhhhhhhhhhhhhhhhhhhhh",
                          "sssssssssssssssssssssssssssssss", "tttttttttttt");
        n += snprintf(big + n, sizeof(big) - n, "],\"ranges\":[");
        for (int i = 0; i < KDASH_CALENDAR_RANGES_MAX; i++) {
            n += snprintf(big + n, sizeof(big) - n,
                          "%s{\"start\":\"2025-12-%02d\",\"end\":"
                          "\"2027-01-%02d\",\"kind\":\"vacation\","
                          "\"label\":\"",
                          i ? "," : "", 10 + i, 10 + i);
            for (int k = 0; k < KDASH_CALENDAR_NAME_CHARS; k++)
                n += snprintf(big + n, sizeof(big) - n, "\\ud83c\\udf34");
            n += snprintf(big + n, sizeof(big) - n, "\"}");
        }
        n += snprintf(big + n, sizeof(big) - n, "]}");
        CHECK(n > 8192 && n < FEED_VALUE_MAX,
              "a full-cap calendar is %d bytes: over 8 KB, under VALUE_MAX",
              n);

        arm(NULL, 0, 0);
        fake.value = big;
        memset(&cal, POISON, sizeof(cal));
        CHECK(kdash_calendar(c, &cal) == KDASH_OK, "and reads whole");
        CHECK(cal.days_count == KDASH_CALENDAR_DAYS_MAX && !cal.days_truncated &&
                  cal.days_skipped == 0 &&
                  strlen(cal.days[63].holiday) == 31 &&
                  strlen(cal.days[63].short_label) == 12 &&
                  cal.ranges_count == KDASH_CALENDAR_RANGES_MAX &&
                  !cal.ranges_truncated && cal.ranges_skipped == 0 &&
                  strlen(cal.ranges[15].label) == 124,
              "with every entry, every range and every string whole");
    }

    /* ---- kdash:agents (CD-31): one fixed key, one GET ---- */

    static kdash_agents_t ag; /* ~34 KB */
    arm(NULL, 0, 0);
    fake.value = AGENTS_JSON;
    memset(&ag, POISON, sizeof(ag));
    CHECK(kdash_agents(c, &ag) == KDASH_OK, "agents reads");
    CHECK(strcmp(fake.last_key, "kdash:agents") == 0,
          "from kdash:agents, got \"%s\"", fake.last_key);
    CHECK(ag.bars_count == 1 && ag.bars[0].overseer &&
              ag.bars[0].state == KDASH_AGENT_WORKING,
          "and parses");

    arm(NULL, 1, 0);
    fake.value = AGENTS_JSON;
    memset(&ag, POISON, sizeof(ag));
    CHECK(kdash_agents(c, &ag) == KDASH_UNAVAIL,
          "agents: an unreachable endpoint is UNAVAIL");
    CHECK(all_zero(&ag, sizeof(ag)), "and out is zeroed");

    arm(NULL, 0, 1);
    fake.value = AGENTS_JSON;
    memset(&ag, POISON, sizeof(ag));
    CHECK(kdash_agents(c, &ag) == KDASH_ABSENT,
          "agents: no publisher yet is ABSENT");
    CHECK(all_zero(&ag, sizeof(ag)), "and out is zeroed");

    arm(NULL, 0, 0);
    fake.value = "{\"ts\":1,\"expected_refresh_s\":60,\"bars\":[]}";
    memset(&ag, POISON, sizeof(ag));
    CHECK(kdash_agents(c, &ag) == KDASH_ABSENT,
          "a record with no window is ABSENT, never an idle fleet");
    CHECK(all_zero(&ag, sizeof(ag)), "and out is zeroed");

    /* The largest record the schema allows: 96 bars, every string at its
     * bound, every number at its widest, every link present -- and every
     * name 31 astral characters written as `\uXXXX\uXXXX` escapes, which is
     * what a writer's default JSON encoder emits (Python's ensure_ascii) and
     * costs 12 wire bytes per character the schema counts as one -- and,
     * since sprint 033, 8 waits on every bar with every stamp at its widest.
     * It is the biggest record any schema here allows, and the reason
     * VALUE_MAX is 128 KB (CD-31, and its sprint 033 addendum). */
    {
        static char name[31 * 12 + 1];
        for (int i = 0; i < 31; i++)
            memcpy(name + 12 * i, "\\ud83d\\ude00", 12);
        name[31 * 12] = '\0';
        static char big[131072];
        int n = snprintf(big, sizeof(big),
                         "{\"ts\":1794700000.123456,\"expected_refresh_s\":86400,"
                         "\"window_s\":604800,\"bars\":[");
        for (int i = 0; i < KDASH_AGENTS_BARS_MAX; i++) {
            n += snprintf(big + n, sizeof(big) - n,
                          "%s{\"id\":\"%023d\",\"host\":\"%s\",\"name\":\"%s\","
                          "\"start\":1794680000.123456,"
                          "\"end\":1794699999.123456,\"state\":\"working\","
                          "\"shipped\":false,\"overseer\":false,"
                          "\"parent\":\"%023d\",\"waits\":[",
                          i ? "," : "", i, "hhhhhhhhhhhhhhh", name,
                          i ? i - 1 : 95);
            for (int w = 0; w < KDASH_AGENTS_WAITS_MAX; w++)
                n += snprintf(big + n, sizeof(big) - n,
                              "%s[%d.123456,%d.123456]", w ? "," : "",
                              1794680000 + w * 2400,
                              1794680000 + w * 2400 + 1800);
            n += snprintf(big + n, sizeof(big) - n, "]}");
        }
        n += snprintf(big + n, sizeof(big) - n, "]}");
        CHECK(n > 65536 && n < FEED_VALUE_MAX,
              "a full-cap agents record is %d bytes: over 64 KB, under "
              "VALUE_MAX",
              n);

        arm(NULL, 0, 0);
        fake.value = big;
        memset(&ag, POISON, sizeof(ag));
        CHECK(kdash_agents(c, &ag) == KDASH_OK, "and reads whole");
        CHECK(ag.bars_count == KDASH_AGENTS_BARS_MAX && !ag.bars_truncated &&
                  ag.bars_skipped == 0 && strlen(ag.bars[95].name) == 31 * 4 &&
                  strlen(ag.bars[95].id) == 23 &&
                  strlen(ag.bars[95].host) == 15 &&
                  ag.bars[95].waits_count == KDASH_AGENTS_WAITS_MAX &&
                  ag.waits_skipped == 0 && !ag.waits_truncated,
              "with every bar, every string and every wait whole");
    }

    /* ---- kdash:signal:panel (CD-35): one fixed key, one GET ---- */

    arm(NULL, 0, 0);
    fake.value = SIGNAL_JSON;
    memset(&sig, POISON, sizeof(sig));
    CHECK(kdash_signal_panel(c, &sig) == KDASH_OK, "signal panel reads");
    CHECK(strcmp(fake.last_key, "kdash:signal:panel") == 0,
          "from kdash:signal:panel, got \"%s\"", fake.last_key);
    CHECK(sig.layers_count == 1 && sig.rings_count == 1 && sig.rings[0].r == 11,
          "and parses");

    arm(NULL, 1, 0);
    fake.value = SIGNAL_JSON;
    memset(&sig, POISON, sizeof(sig));
    CHECK(kdash_signal_panel(c, &sig) == KDASH_UNAVAIL,
          "signal panel: an unreachable endpoint is UNAVAIL");
    CHECK(all_zero(&sig, sizeof(sig)), "and out is zeroed");

    arm(NULL, 0, 1);
    fake.value = SIGNAL_JSON;
    memset(&sig, POISON, sizeof(sig));
    CHECK(kdash_signal_panel(c, &sig) == KDASH_ABSENT,
          "signal panel: no writer yet is ABSENT");
    CHECK(all_zero(&sig, sizeof(sig)), "and out is zeroed");

    /* Past the contract's 16 KB the record is off-contract: ABSENT, not a
     * truncated parse. Padding keeps it otherwise valid JSON. */
    {
        static char big[KDASH_SIGNAL_RECORD_MAX + 64];
        size_t n = strlen(SIGNAL_JSON);
        memset(big, ' ', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        memcpy(big, SIGNAL_JSON, n);
        arm(NULL, 0, 0);
        fake.value = big;
        memset(&sig, POISON, sizeof(sig));
        CHECK(kdash_signal_panel(c, &sig) == KDASH_ABSENT,
              "a signal panel over 16 KB is ABSENT");
        CHECK(all_zero(&sig, sizeof(sig)), "and out is zeroed");
        CHECK(KDASH_SIGNAL_RECORD_MAX < FEED_VALUE_MAX,
              "the contract's limit sits under VALUE_MAX, so the clamp never "
              "cuts a valid record");
    }

    /* ---- putting it back ---- */

    kdash_feed_set_io(NULL);
    CHECK(kdash_feed_io() == kdash_feed_io_real(), "NULL restores the real I/O");

    kdash_conn_free(c);
    return TEST_RESULT();
}
