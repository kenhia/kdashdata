/**
 * @file kdash_feed.c
 * Typed readers: Redis I/O plus the pure key/payload cores. This unit and
 * kdash_conn.c are the only ones that see hiredis.
 */
#include "kdash/kdash_feed.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kdash_conn_internal.h"
#include "kdash_feed_internal.h"

/* Longest payload we will pull for one record. kpidash's are well under 2 KB.
 * The largest a schema allows is a kdash:agents at every cap — 96 bars with
 * every string at its bound and 8 waits each (sprint 033) — at about 85 KB
 * when every name is 31 astral characters written as `\u` escape pairs
 * (CD-31). Before waits it was about 55 KB, and 64 KB was enough. A kdash:calendar at every cap is about 9.4 KB (CD-30) and a
 * kdash:korg:pulse about 3 KB (CD-28); all measured in test_feed. A
 * kdash:signal:panel is at most 16 KB by contract (CD-35) -- live records run
 * 0.4 to 5 KB, 2.3 KB measured on 2026-12-13 -- and its parser refuses
 * anything longer, so a clamp here never truncates one into a parse. This is a
 * clamp on a reply hiredis has already allocated, not a buffer. */
#define VALUE_MAX 131072

/* ---- the I/O seam -------------------------------------------------------- */
/*
 * Every reader below reaches Redis through `feed_io`, never through hiredis
 * directly -- which is what lets a test fail the Nth read of a SCAN'd list and
 * hold the counted readers to their own -1 contract. The rationale, the
 * boundary and the CD-10 narrowing are in kdash_feed_internal.h; this is just
 * the wiring.
 *
 * Forward-declared rather than defined here so the real implementations stay
 * next to the code that reads like their documentation.
 */
static bool real_scan_keys(kdash_conn_t *c, const char *match,
                           kdash_scan_visit_fn visit, void *vctx);
static kdash_status_t real_get_string(kdash_conn_t *c, const char *key,
                                      redisReply **out);
static kdash_status_t real_get_hash(kdash_conn_t *c, const char *key,
                                    redisReply **out);

static const kdash_feed_io_t REAL_IO = {
    .scan_keys = real_scan_keys,
    .get_string = real_get_string,
    .get_hash = real_get_hash,
    .free_reply = freeReplyObject,
};

/* Installed at load, so a consumer that never hears of the seam gets hiredis
 * without calling anything. */
static const kdash_feed_io_t *feed_io = &REAL_IO;

const kdash_feed_io_t *kdash_feed_io(void) { return feed_io; }
const kdash_feed_io_t *kdash_feed_io_real(void) { return &REAL_IO; }

void kdash_feed_set_io(const kdash_feed_io_t *io) {
    feed_io = io ? io : &REAL_IO;
}

/* ---- shared helpers ------------------------------------------------------ */

/* GET one key. KDASH_OK hands back a borrowed reply the caller must free;
 * every other status has already freed (or never took) one. */
static kdash_status_t real_get_string(kdash_conn_t *c, const char *key,
                                      redisReply **out) {
    *out = NULL;
    if (!kdash_conn_ensure(c))
        return KDASH_UNAVAIL;

    redisReply *r = redisCommand(c->ctx, "GET %s", key);
    if (!r) {
        /* The context is in error now; ensure() will rebuild it after the
         * backoff. Report unreachable rather than absent — an absent key and a
         * dead socket mean opposite things to a panel. */
        kdash_conn_fail(c);
        return KDASH_UNAVAIL;
    }
    if (r->type != REDIS_REPLY_STRING || r->len == 0) {
        freeReplyObject(r);
        return KDASH_ABSENT; /* missing, expired, or the wrong type */
    }
    *out = r;
    return KDASH_OK;
}

/* Run one bounded SCAN pass, handing every matching key to `visit`. Returns
 * false when the endpoint was unreachable. `visit` returns false to stop the
 * pass early (its output buffer is full). */
static bool real_scan_keys(kdash_conn_t *c, const char *match,
                           kdash_scan_visit_fn visit, void *vctx) {
    if (!kdash_conn_ensure(c))
        return false;

    unsigned long long cursor = 0;
    for (int batch = 0; batch < KDASH_SCAN_BATCHES; batch++) {
        char curbuf[32];
        snprintf(curbuf, sizeof(curbuf), "%llu", cursor);
        redisReply *r = redisCommand(c->ctx, "SCAN %s MATCH %s COUNT %d", curbuf,
                                     match, KDASH_SCAN_COUNT);
        if (!r) {
            kdash_conn_fail(c);
            return false;
        }
        if (r->type != REDIS_REPLY_ARRAY || r->elements != 2 ||
            !r->element[0] || r->element[0]->type != REDIS_REPLY_STRING) {
            freeReplyObject(r);
            return false;
        }

        cursor = strtoull(r->element[0]->str, NULL, 10);
        redisReply *keys = r->element[1];
        bool keep_going = true;
        if (keys && keys->type == REDIS_REPLY_ARRAY) {
            for (size_t i = 0; i < keys->elements; i++) {
                redisReply *k = keys->element[i];
                if (!k || k->type != REDIS_REPLY_STRING)
                    continue;
                if (!visit(k->str, (size_t)k->len, vctx)) {
                    keep_going = false;
                    break;
                }
            }
        }
        freeReplyObject(r);

        if (!keep_going || cursor == 0)
            break;
        /* Falling out of the loop on KDASH_SCAN_BATCHES is deliberate: a
         * keyspace big enough to need more passes than that is not one a
         * dashboard should be walking on its render thread. */
    }
    return true;
}

/* ---- kpidash:clients ----------------------------------------------------- */

int kdash_clients(kdash_conn_t *c, char out[][KDASH_TOKEN_MAX], int max,
                  int *skipped) {
    if (skipped)
        *skipped = 0;
    if (!c || !out || max <= 0)
        return 0;
    if (!kdash_conn_ensure(c))
        return -1;

    redisReply *r = redisCommand(c->ctx, "SMEMBERS %s", KDASH_KEY_CLIENTS);
    if (!r) {
        kdash_conn_fail(c);
        return -1;
    }
    if (r->type != REDIS_REPLY_ARRAY) {
        freeReplyObject(r);
        return 0; /* absent set: reachable, nobody publishing */
    }

    int n = 0;
    for (size_t i = 0; i < r->elements && n < max; i++) {
        redisReply *m = r->element[i];
        if (!m || m->type != REDIS_REPLY_STRING) {
            if (skipped)
                (*skipped)++;
            continue;
        }
        /* The set holds bare hostnames, so the token contract is the whole
         * grammar here — and it is the only thing standing between a member
         * somebody typed by hand and a constructed key. */
        if (!kdash_token_ok(m->str, (size_t)m->len) ||
            (size_t)m->len + 1 > KDASH_TOKEN_MAX) {
            if (skipped)
                (*skipped)++;
            continue;
        }
        memcpy(out[n], m->str, (size_t)m->len);
        out[n][m->len] = '\0';
        n++;
    }
    freeReplyObject(r);
    return n;
}

/* ---- per-host client feeds ----------------------------------------------- */

/* Shared body for the three expiring per-host feeds: build the key from a
 * revalidated host, GET it, hand the bytes to the pure parser. */
static kdash_status_t get_client_feed(kdash_conn_t *c, const char *host,
                                      kdash_client_feed_t feed,
                                      bool (*parse)(const char *, size_t, void *),
                                      void *out) {
    if (!c || !host || !out)
        return KDASH_ABSENT;

    char key[KDASH_KEY_MAX];
    if (!kdash_client_key(key, sizeof(key), host, feed))
        return KDASH_ABSENT; /* a host that fails the contract has no key */

    redisReply *r = NULL;
    kdash_status_t st = feed_io->get_string(c, key, &r);
    if (st != KDASH_OK)
        return st;

    size_t len = (size_t)r->len;
    if (len > VALUE_MAX)
        len = VALUE_MAX;
    bool ok = parse(r->str, len, out);
    feed_io->free_reply(r);
    return ok ? KDASH_OK : KDASH_ABSENT;
}

static bool parse_health_v(const char *j, size_t n, void *out) {
    return kdash_parse_health(j, n, (kdash_health_t *)out);
}
static bool parse_telemetry_v(const char *j, size_t n, void *out) {
    return kdash_parse_telemetry(j, n, (kdash_telemetry_t *)out);
}
static bool parse_dev_telemetry_v(const char *j, size_t n, void *out) {
    return kdash_parse_dev_telemetry(j, n, (kdash_dev_telemetry_t *)out);
}

kdash_status_t kdash_health(kdash_conn_t *c, const char *host,
                            kdash_health_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    return get_client_feed(c, host, KDASH_CLIENT_HEALTH, parse_health_v, out);
}

kdash_status_t kdash_telemetry(kdash_conn_t *c, const char *host,
                               kdash_telemetry_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    return get_client_feed(c, host, KDASH_CLIENT_TELEMETRY, parse_telemetry_v,
                           out);
}

kdash_status_t kdash_dev_telemetry(kdash_conn_t *c, const char *host,
                                   kdash_dev_telemetry_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    return get_client_feed(c, host, KDASH_CLIENT_DEV_TELEMETRY,
                           parse_dev_telemetry_v, out);
}

/* ---- ts-owned families (SCAN + GET) -------------------------------------- */

/* Collected keys for one SCAN pass. The keys are gathered first and read
 * after, because issuing a GET mid-SCAN on the same connection would
 * interleave with the cursor's own replies. */
#define SCAN_KEYS_MAX 256

typedef struct {
    char keys[SCAN_KEYS_MAX][KDASH_KEY_MAX];
    int n;
    int skipped;
    int max; /* stop collecting once the caller's buffer would be full */
} keyset_t;

static bool collect_key(const char *key, size_t keylen, void *vctx) {
    keyset_t *ks = (keyset_t *)vctx;
    if (ks->n >= SCAN_KEYS_MAX || ks->n >= ks->max)
        return false;
    if (keylen + 1 > KDASH_KEY_MAX) {
        ks->skipped++;
        return true;
    }
    memcpy(ks->keys[ks->n], key, keylen);
    ks->keys[ks->n][keylen] = '\0';
    ks->n++;
    return true;
}

int kdash_services(kdash_conn_t *c, kdash_service_t *out, int max,
                   int *skipped) {
    if (skipped)
        *skipped = 0;
    if (!c || !out || max <= 0)
        return 0;

    keyset_t ks = {.max = max};
    if (!feed_io->scan_keys(c, KDASH_KEY_SERVICES_PFX "*:*", collect_key, &ks)) {
        /* The SCAN itself did not complete. Same contract as the mid-list drop
         * below, so the same state: -1, `out` zeroed, `*skipped` 0. Until
         * sprint 016 this path returned -1 with `out` untouched, which the
         * header already promised it would not (WI 2246). */
        memset(out, 0, (size_t)max * sizeof(*out));
        return -1;
    }

    int n = 0;
    for (int i = 0; i < ks.n && n < max; i++) {
        kdash_service_t *s = &out[n];
        memset(s, 0, sizeof(*s));
        size_t keylen = strlen(ks.keys[i]);
        /* The choke point: a key that is not exactly 4 segments, or whose
         * name/host fails the token contract, is skipped here and never
         * reaches a GET. */
        if (!kdash_service_key_parse(ks.keys[i], keylen, s->name, sizeof(s->name),
                                     s->host, sizeof(s->host))) {
            ks.skipped++;
            continue;
        }

        redisReply *r = NULL;
        kdash_status_t st = feed_io->get_string(c, ks.keys[i], &r);
        if (st == KDASH_UNAVAIL) {
            /* The endpoint went away mid-read. Handing back the rows gathered
             * so far would be a partial list indistinguishable from a complete
             * one, which on these panels renders as "the missing ones are
             * gone" — a confident wrong answer where -1 is an honest
             * unavailable. See kdash_feed.h. `*skipped` is already 0 from the
             * function head and 0 is now the truth: nothing was read. */
            memset(out, 0, (size_t)max * sizeof(*out));
            return -1;
        }
        if (st != KDASH_OK) {
            ks.skipped++;
            continue; /* raced with an expiry or a delete */
        }
        size_t len = (size_t)r->len;
        if (len > VALUE_MAX)
            len = VALUE_MAX;
        bool ok = kdash_parse_service(r->str, len, s);
        feed_io->free_reply(r);
        if (ok)
            n++;
        else
            ks.skipped++;
    }

    if (skipped)
        *skipped = ks.skipped;
    return n;
}

int kdash_apttemps(kdash_conn_t *c, kdash_apttemps_t *out, int max,
                   int *skipped) {
    if (skipped)
        *skipped = 0;
    if (!c || !out || max <= 0)
        return 0;

    keyset_t ks = {.max = max};
    if (!feed_io->scan_keys(c, KDASH_KEY_APTTEMPS_PFX "*", collect_key, &ks)) {
        /* See kdash_services(): a SCAN that did not complete leaves the same
         * state as a mid-list drop. */
        memset(out, 0, (size_t)max * sizeof(*out));
        return -1;
    }

    int n = 0;
    for (int i = 0; i < ks.n && n < max; i++) {
        kdash_apttemps_t *a = &out[n];
        memset(a, 0, sizeof(*a));
        size_t keylen = strlen(ks.keys[i]);
        if (!kdash_apttemps_key_parse(ks.keys[i], keylen, a->zone,
                                      sizeof(a->zone))) {
            ks.skipped++;
            continue;
        }

        redisReply *r = NULL;
        kdash_status_t st = feed_io->get_string(c, ks.keys[i], &r);
        if (st == KDASH_UNAVAIL) {
            /* The endpoint went away mid-read. Handing back the rows gathered
             * so far would be a partial list indistinguishable from a complete
             * one, which on these panels renders as "the missing ones are
             * gone" — a confident wrong answer where -1 is an honest
             * unavailable. See kdash_feed.h. `*skipped` is already 0 from the
             * function head and 0 is now the truth: nothing was read. */
            memset(out, 0, (size_t)max * sizeof(*out));
            return -1;
        }
        if (st != KDASH_OK) {
            ks.skipped++;
            continue;
        }
        size_t len = (size_t)r->len;
        if (len > VALUE_MAX)
            len = VALUE_MAX;
        bool ok = kdash_parse_apttemps(r->str, len, a);
        feed_io->free_reply(r);
        if (ok)
            n++;
        else
            ks.skipped++;
    }

    if (skipped)
        *skipped = ks.skipped;
    return n;
}

/* ---- panel control: three verbs, one GET each ---------------------------- */

/* The half the three control readers share: build this family's key for
 * `host`, fill the record's identity from that host, and GET it. The verb —
 * which key builder, which parser, which record — is all that differs
 * (CD-22), so keeping the common half here is what stops the three drifting
 * apart the way a copied reader always eventually does.
 *
 * `kdash:panelmode:` + a 63-char token fits KDASH_KEY_MAX with room to spare;
 * the kpidash client family's `:dev_telemetry` suffix is what sizes that. */
static kdash_status_t panel_cmd_get(kdash_conn_t *c, const char *host,
                                    bool (*build_key)(char *, size_t,
                                                      const char *),
                                    char *host_out, size_t host_outsz,
                                    redisReply **r) {
    char key[KDASH_KEY_MAX];
    if (!build_key(key, sizeof(key), host))
        return KDASH_ABSENT; /* a host that fails the contract has no key */

    /* Identity comes from the key, and the builder just revalidated it, so
     * the token contract bounds this copy at 63 chars. */
    size_t hlen = strlen(host);
    if (hlen + 1 > host_outsz)
        return KDASH_ABSENT;
    memcpy(host_out, host, hlen);
    host_out[hlen] = '\0';

    return feed_io->get_string(c, key, r);
}

kdash_status_t kdash_panel(kdash_conn_t *c, const char *host,
                           kdash_panel_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    if (!c || !host || !out)
        return KDASH_ABSENT;

    redisReply *r = NULL;
    kdash_status_t st = panel_cmd_get(c, host, kdash_panel_key, out->host,
                                      sizeof(out->host), &r);
    if (st != KDASH_OK) {
        memset(out, 0, sizeof(*out));
        return st;
    }

    size_t len = (size_t)r->len;
    if (len > VALUE_MAX)
        len = VALUE_MAX;
    bool ok = kdash_parse_panel(r->str, len, out);
    feed_io->free_reply(r);
    if (!ok) {
        memset(out, 0, sizeof(*out));
        return KDASH_ABSENT;
    }
    return KDASH_OK;
}

kdash_status_t kdash_panelmode(kdash_conn_t *c, const char *host,
                               kdash_panelmode_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    if (!c || !host || !out)
        return KDASH_ABSENT;

    redisReply *r = NULL;
    kdash_status_t st = panel_cmd_get(c, host, kdash_panelmode_key, out->host,
                                      sizeof(out->host), &r);
    if (st != KDASH_OK) {
        memset(out, 0, sizeof(*out));
        return st;
    }

    size_t len = (size_t)r->len;
    if (len > VALUE_MAX)
        len = VALUE_MAX;
    bool ok = kdash_parse_panelmode(r->str, len, out);
    feed_io->free_reply(r);
    if (!ok) {
        memset(out, 0, sizeof(*out));
        return KDASH_ABSENT;
    }
    return KDASH_OK;
}

kdash_status_t kdash_panelshot(kdash_conn_t *c, const char *host,
                               kdash_panelshot_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    if (!c || !host || !out)
        return KDASH_ABSENT;

    redisReply *r = NULL;
    kdash_status_t st = panel_cmd_get(c, host, kdash_panelshot_key, out->host,
                                      sizeof(out->host), &r);
    if (st != KDASH_OK) {
        memset(out, 0, sizeof(*out));
        return st;
    }

    size_t len = (size_t)r->len;
    if (len > VALUE_MAX)
        len = VALUE_MAX;
    bool ok = kdash_parse_panelshot(r->str, len, out);
    feed_io->free_reply(r);
    if (!ok) {
        memset(out, 0, sizeof(*out));
        return KDASH_ABSENT;
    }
    return KDASH_OK;
}

/* ---- the status feeds: one fixed key, one GET each (CD-28) --------------- */

/* GET a fixed key and parse it as one JSON document. The fixed-key readers
 * differ only in key, parser and record, so this is the whole of each. */
static kdash_status_t get_fixed_json(kdash_conn_t *c, const char *key,
                                     bool (*parse)(const char *, size_t, void *),
                                     void *out, size_t outsz) {
    if (out)
        memset(out, 0, outsz);
    if (!c || !out)
        return KDASH_ABSENT;

    redisReply *r = NULL;
    kdash_status_t st = feed_io->get_string(c, key, &r);
    if (st != KDASH_OK)
        return st;

    size_t len = (size_t)r->len;
    if (len > VALUE_MAX)
        len = VALUE_MAX;
    bool ok = parse(r->str, len, out);
    feed_io->free_reply(r);
    if (!ok) {
        memset(out, 0, outsz);
        return KDASH_ABSENT;
    }
    return KDASH_OK;
}

static bool parse_korg_pulse_v(const char *j, size_t n, void *out) {
    return kdash_parse_korg_pulse(j, n, out);
}
static bool parse_klams_status_v(const char *j, size_t n, void *out) {
    return kdash_parse_klams_status(j, n, out);
}

kdash_status_t kdash_korg_pulse(kdash_conn_t *c, kdash_korg_pulse_t *out) {
    return get_fixed_json(c, KDASH_KEY_KORG_PULSE, parse_korg_pulse_v, out,
                          sizeof(*out));
}

kdash_status_t kdash_klams_status(kdash_conn_t *c, kdash_klams_status_t *out) {
    return get_fixed_json(c, KDASH_KEY_KLAMS_STATUS, parse_klams_status_v, out,
                          sizeof(*out));
}

static bool parse_calendar_v(const char *j, size_t n, void *out) {
    return kdash_parse_calendar(j, n, out);
}

kdash_status_t kdash_calendar(kdash_conn_t *c, kdash_calendar_t *out) {
    return get_fixed_json(c, KDASH_KEY_CALENDAR, parse_calendar_v, out,
                          sizeof(*out));
}

static bool parse_agents_v(const char *j, size_t n, void *out) {
    return kdash_parse_agents(j, n, out);
}

kdash_status_t kdash_agents(kdash_conn_t *c, kdash_agents_t *out) {
    return get_fixed_json(c, KDASH_KEY_AGENTS, parse_agents_v, out,
                          sizeof(*out));
}

static bool parse_signal_panel_v(const char *j, size_t n, void *out) {
    return kdash_parse_signal_panel(j, n, out);
}

kdash_status_t kdash_signal_panel(kdash_conn_t *c, kdash_signal_panel_t *out) {
    return get_fixed_json(c, KDASH_KEY_SIGNAL_PANEL, parse_signal_panel_v, out,
                          sizeof(*out));
}

/* ---- the claude family (HGETALL + LRANGE) -------------------------------- */

/* A session hash is a handful of short fields; the limits hash is the widest
 * in the family at 16 documented ones. The cap is set above that on purpose:
 * `additionalProperties` is true for both schemas, and a cap sitting exactly
 * on today's field count would start silently dropping REQUIRED fields — and
 * so rejecting valid records — the day a writer adds a seventeenth. */
#define CLAUDE_FIELD_MAX  32
#define CLAUDE_VALUE_MAX  512
#define CLAUDE_RECORD_MAX 1024 /* one claude:recent JSON element */

/* Flatten an HGETALL reply (2N bulk strings) into bounded field/value pointer
 * arrays borrowed from the reply — so they live exactly as long as it does.
 * An oversized value is skipped rather than truncated-and-trusted. */
static int reply_to_pairs(const redisReply *r, const char *fields[],
                          const char *values[], int max) {
    if (!r || r->type != REDIS_REPLY_ARRAY || r->elements < 2)
        return 0;
    int n = 0;
    for (size_t i = 0; i + 1 < r->elements && n < max; i += 2) {
        const redisReply *f = r->element[i];
        const redisReply *v = r->element[i + 1];
        if (!f || !v || f->type != REDIS_REPLY_STRING ||
            v->type != REDIS_REPLY_STRING)
            continue;
        if (f->len == 0 || (size_t)v->len > CLAUDE_VALUE_MAX)
            continue;
        fields[n] = f->str;
        values[n] = v->str;
        n++;
    }
    return n;
}

/* HGETALL one key. KDASH_OK hands back a borrowed reply the caller must free;
 * a missing hash is an empty array, i.e. KDASH_ABSENT. */
static kdash_status_t real_get_hash(kdash_conn_t *c, const char *key,
                                    redisReply **out) {
    *out = NULL;
    if (!kdash_conn_ensure(c))
        return KDASH_UNAVAIL;

    redisReply *r = redisCommand(c->ctx, "HGETALL %s", key);
    if (!r) {
        kdash_conn_fail(c);
        return KDASH_UNAVAIL;
    }
    if (r->type != REDIS_REPLY_ARRAY || r->elements < 2) {
        freeReplyObject(r);
        return KDASH_ABSENT; /* missing, expired, or the wrong type */
    }
    *out = r;
    return KDASH_OK;
}

/* Discovery state for one claude:session:* SCAN. Unlike the kpidash SCAN
 * readers this keeps no buffer of raw keys: each key is parsed at the choke
 * point as it arrives and only its two validated segments are kept, straight
 * into the caller's output array. That is a KDASH_CLAUDE_KEY_MAX-sized buffer
 * per row the reader never has to own — and it is why KDASH_KEY_MAX did not
 * have to grow for a family the kpidash readers never see. */
typedef struct {
    kdash_claude_session_t *out;
    int n;
    int max;
    int skipped;
} claude_keys_t;

static bool collect_session_key(const char *key, size_t keylen, void *vctx) {
    claude_keys_t *ks = (claude_keys_t *)vctx;
    if (ks->n >= ks->max)
        return false;

    kdash_claude_session_t *s = &ks->out[ks->n];
    memset(s, 0, sizeof(*s));
    /* The choke point: a key that is not exactly `claude:session:<host>:<sid>`
     * with both tokens clean is skipped here and never reaches an HGETALL. */
    if (!kdash_claude_session_key_parse(key, keylen, s->host, sizeof(s->host),
                                        s->sid, sizeof(s->sid))) {
        ks->skipped++;
        return true;
    }
    ks->n++;
    return true;
}

int kdash_claude_sessions(kdash_conn_t *c, kdash_claude_session_t *out, int max,
                          int *skipped) {
    if (skipped)
        *skipped = 0;
    if (!c || !out || max <= 0)
        return 0;

    /* One-shot under KDASH_SCAN_BATCHES, deliberately: kdeskdash paces this
     * same discovery as a resumable step machine because an LVGL timer drives
     * it there. The commands port; the pacing does not. */
    claude_keys_t ks = {.out = out, .max = max};
    if (!feed_io->scan_keys(c, KDASH_KEY_CLAUDE_SESSION_PFX "*",
                            collect_session_key, &ks)) {
        /* Worse here than for the two kpidash readers, which is why it is
         * worth naming: this visitor parses each key straight into `out` as it
         * arrives, so a SCAN that fails after an earlier batch leaves rows
         * holding a host and a sid and no payload at all. Zeroed, like every
         * other -1. */
        memset(out, 0, (size_t)max * sizeof(*out));
        return -1;
    }

    int discovered = ks.n;
    int n = 0;
    for (int i = 0; i < discovered; i++) {
        /* Copied out first: the parse below zeroes its target, and once
         * compaction starts (n < i) that target is a row still to be read. */
        char host[KDASH_TOKEN_MAX], sid[KDASH_TOKEN_MAX];
        memcpy(host, out[i].host, sizeof(host));
        memcpy(sid, out[i].sid, sizeof(sid));

        char key[KDASH_CLAUDE_KEY_MAX];
        if (!kdash_claude_session_key(key, sizeof(key), host, sid)) {
            ks.skipped++;
            continue;
        }

        redisReply *r = NULL;
        kdash_status_t st = feed_io->get_hash(c, key, &r);
        if (st == KDASH_UNAVAIL) {
            /* The endpoint went away mid-read. Handing back the rows gathered
             * so far would be a partial list indistinguishable from a complete
             * one, which on these panels renders as "the missing ones are
             * gone" — a confident wrong answer where -1 is an honest
             * unavailable. See kdash_feed.h. `*skipped` is already 0 from the
             * function head and 0 is now the truth: nothing was read. */
            memset(out, 0, (size_t)max * sizeof(*out));
            return -1;
        }
        if (st != KDASH_OK) {
            ks.skipped++;
            continue; /* raced with the 7200 s TTL, or with SessionEnd's DEL */
        }

        const char *fields[CLAUDE_FIELD_MAX];
        const char *values[CLAUDE_FIELD_MAX];
        int pairs = reply_to_pairs(r, fields, values, CLAUDE_FIELD_MAX);
        bool ok = pairs > 0 && kdash_parse_claude_session(host, sid, fields,
                                                          values, pairs, &out[n]);
        feed_io->free_reply(r);
        if (ok)
            n++;
        else
            ks.skipped++;
    }

    /* Rows the loop never reached (compaction left them holding a stale
     * host/sid pair) are not results. */
    for (int i = n; i < discovered; i++)
        memset(&out[i], 0, sizeof(out[i]));

    if (skipped)
        *skipped = ks.skipped;
    return n;
}

kdash_status_t kdash_claude_limits(kdash_conn_t *c, kdash_claude_limits_t *out) {
    if (out)
        memset(out, 0, sizeof(*out));
    if (!c || !out)
        return KDASH_ABSENT;

    redisReply *r = NULL;
    kdash_status_t st = feed_io->get_hash(c, KDASH_KEY_CLAUDE_LIMITS, &r);
    if (st != KDASH_OK)
        return st;

    const char *fields[CLAUDE_FIELD_MAX];
    const char *values[CLAUDE_FIELD_MAX];
    int pairs = reply_to_pairs(r, fields, values, CLAUDE_FIELD_MAX);
    bool ok = pairs > 0 && kdash_parse_claude_limits(fields, values, pairs, out);
    feed_io->free_reply(r);
    return ok ? KDASH_OK : KDASH_ABSENT;
}

int kdash_claude_recent(kdash_conn_t *c, kdash_claude_recent_t *out, int max,
                        int *skipped) {
    if (skipped)
        *skipped = 0;
    if (!c || !out || max <= 0)
        return 0;
    if (!kdash_conn_ensure(c))
        return -1;

    redisReply *r =
        redisCommand(c->ctx, "LRANGE %s 0 %d", KDASH_KEY_CLAUDE_RECENT, max - 1);
    if (!r) {
        kdash_conn_fail(c);
        return -1;
    }
    if (r->type != REDIS_REPLY_ARRAY) {
        freeReplyObject(r);
        return 0; /* absent list: reachable, nothing has ended lately */
    }

    int n = 0, bad = 0;
    for (size_t i = 0; i < r->elements && n < max; i++) {
        const redisReply *e = r->element[i];
        if (!e || e->type != REDIS_REPLY_STRING || e->len == 0 ||
            (size_t)e->len > CLAUDE_RECORD_MAX) {
            bad++;
            continue;
        }
        if (kdash_parse_claude_recent(e->str, (size_t)e->len, &out[n]))
            n++;
        else
            bad++;
    }
    freeReplyObject(r);

    if (skipped)
        *skipped = bad;
    return n;
}
