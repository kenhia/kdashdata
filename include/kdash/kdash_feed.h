/**
 * @file kdash_feed.h
 * Typed readers for the schema'd feeds — the five kpidash ones, the three
 * panel control ones, the three claude ones, and the two status feeds. A consumer using these needs no
 * knowledge of key grammar, SCAN, HGETALL, hiredis reply types, or the
 * difference between the two freshness models — which is the whole point of
 * the library existing once instead of three times.
 *
 * Every reader:
 *   - connects lazily through the handle and honours its backoff (CD-6);
 *   - validates each discovered key at the choke point and SKIPS what fails,
 *     counting it rather than crashing or guessing (rules.md);
 *   - parses each payload against its schema, rejecting a record whole when a
 *     required field is missing or malformed, and counting that too;
 *   - is read-only (CD-5).
 *
 * Freshness is deliberately NOT applied here. The expiring feeds answer it by
 * key absence (KDASH_ABSENT), and the ts-owned feeds hand back `ts` so the
 * caller applies its own window with kdash_freshness.h — that is what
 * "reader-owned staleness" means, and a library that pre-filtered stale
 * records would take the decision away from the panel that has to render them.
 */
#ifndef KDASH_FEED_H
#define KDASH_FEED_H

#include <stdbool.h>

#include "kdash/kdash_conn.h"
#include "kdash/kdash_keys.h"
#include "kdash/kdash_payload.h"

typedef enum {
    KDASH_OK = 0,   /* key present and parsed into *out                     */
    KDASH_ABSENT,   /* key missing, expired, empty or malformed (out zeroed) */
    KDASH_UNAVAIL,  /* endpoint unreachable this attempt (out zeroed)        */
} kdash_status_t;

/* Hard caps on one read, so a runaway keyspace cannot stall a render loop.
 * A pass that hits the batch cap returns what it found; it does not error. */
#define KDASH_SCAN_COUNT   100
#define KDASH_SCAN_BATCHES 64

/* Enumerate the hosts publishing client feeds: SMEMBERS kpidash:clients, each
 * member validated against the token contract. Returns the number written, or
 * -1 when the endpoint was unreachable — 0 means "reachable, nobody
 * publishing", which is a different thing a panel must be able to say.
 * `skipped` (optional) counts members that failed the contract. */
int kdash_clients(kdash_conn_t *c, char out[][KDASH_TOKEN_MAX], int max,
                  int *skipped);

/* The three per-host client feeds. `host` is revalidated before a key is
 * built, so a value round-tripped through config or Redis cannot construct a
 * key. Absence is meaningful for all three: these are the expiring feeds, and
 * KDASH_ABSENT means the publisher is offline (its TTL lapsed). */
kdash_status_t kdash_health(kdash_conn_t *c, const char *host,
                            kdash_health_t *out);
kdash_status_t kdash_telemetry(kdash_conn_t *c, const char *host,
                               kdash_telemetry_t *out);
kdash_status_t kdash_dev_telemetry(kdash_conn_t *c, const char *host,
                                   kdash_dev_telemetry_t *out);

/* ---- the counted readers ------------------------------------------------
 *
 * kdash_services(), kdash_apttemps() and kdash_claude_sessions() all SCAN for
 * keys and then read each one, so unlike the single-key readers they can lose
 * the endpoint half way through a list. They share one rule:
 *
 *   -1 means the read did not complete. `out` is zeroed and `*skipped` is 0,
 *   and NEITHER carries information. A non-negative return is a COMPLETE list.
 *
 * The tempting alternative — hand back the rows gathered before the endpoint
 * dropped — is what these readers did until sprint 009, and it is a confident
 * wrong answer. A partial list is indistinguishable from a complete one at the
 * call site, and on every panel that consumes these feeds the missing rows
 * render as absent things: services that are not running, zones whose sensor
 * died, Claude sessions that ended. That is strictly worse than one tick of
 * "unavailable", which is what the next tick's lazy reconnect (CD-6) costs.
 * It is CD-18's argument in a different dress — a reader that cannot see all
 * of a feed must not render the gap as an all-clear.
 *
 * `kdash_clients()` and `kdash_claude_recent()` are single round trips and
 * cannot fail this way, so the rule is vacuous for them.
 *
 * **The rule is under test as of sprint 016.** It could not be until then:
 * triggering it means losing the endpoint BETWEEN the SCAN and a per-key read,
 * which against the live fleet Redis would mean killing a service three
 * dashboards read. `src/kdash_feed_internal.h` puts that I/O behind four
 * function pointers so `tests/test_feed.c` can fail the Nth read and hold
 * these three to every clause above -- including the one a SCAN failure used
 * to break, which is how the gap was found (WI 2246). The seam is internal and
 * changes nothing a consumer links against; the CD-10 narrowing it represents
 * is recorded in docs/architecture.md. */

/* SCAN kpidash:services:*:* and read every conforming card. Keys that are not
 * exactly 4 segments are ignored (the additive-evolution rule); the `_` host
 * sentinel arrives as an empty `host`. Returns the count written, or -1 when
 * unreachable — including a mid-list drop; see above. `skipped` counts keys
 * rejected by the grammar plus payloads rejected by their schema.
 *
 * Staleness is the caller's: compare each `ts` against
 * KDASH_SERVICES_WINDOW_S. */
int kdash_services(kdash_conn_t *c, kdash_service_t *out, int max, int *skipped);

/* SCAN kpidash:apttemps:* — same contract, KDASH_APTTEMPS_WINDOW_S window. */
int kdash_apttemps(kdash_conn_t *c, kdash_apttemps_t *out, int max,
                   int *skipped);

/* GET kdash:panel:<host> — the control feed for one panel (CD-17). This is a
 * `kdash:*` family on the central Redis, so it runs on an ordinary default
 * handle, NOT the claude one. `host` is revalidated before the key is built.
 *
 * One round trip and no SCAN, so it fits inside a staggered per-tick budget:
 * a panel reads the key with its own name on it.
 *
 * KDASH_ABSENT means nobody has ever commanded this panel — "no opinion" — and
 * is deliberately distinct from KDASH_UNAVAIL, which means the endpoint did not
 * answer. Nothing is filtered by age: `ts` comes back verbatim so the caller
 * does its own edge detection with kdash_panel_actionable(). */
kdash_status_t kdash_panel(kdash_conn_t *c, const char *host,
                           kdash_panel_t *out);

/* GET kdash:panelmode:<host> and GET kdash:panelshot:<host> — the other two
 * verbs of the same control cluster (CD-22). Everything kdash_panel() says
 * above applies unchanged: the central stem and not the claude one, one round
 * trip and no SCAN, `host` revalidated before the key is built, KDASH_ABSENT
 * for "nobody has ever commanded this panel this way" as against KDASH_UNAVAIL
 * for "the endpoint did not answer", and nothing filtered by age.
 *
 * Each verb keeps its OWN acted stamp. A screenshot and a mode switch are
 * separate commands with separate edges — that is why they are separate keys —
 * so a caller holds one `acted_ts` per reader and judges each of them with
 * kdash_cmd_actionable(). Sharing one stamp across the three would make acting
 * on any command suppress the next one of a different kind. */
kdash_status_t kdash_panelmode(kdash_conn_t *c, const char *host,
                               kdash_panelmode_t *out);
kdash_status_t kdash_panelshot(kdash_conn_t *c, const char *host,
                               kdash_panelshot_t *out);

/* GET kdash:korg:pulse and GET kdash:klams:status — the status feeds (CD-28).
 * One fixed key each on the central stem, one round trip, no SCAN.
 *
 * KDASH_ABSENT means no publisher has written the key, or it is not
 * schema-valid; KDASH_UNAVAIL means the endpoint did not answer. Neither is
 * filtered by age: judge `ts` with kdash_cadence_stale() against the record's
 * own `expected_refresh_s`. For klams, a FRESH record whose health is
 * KDASH_KLAMS_DOWN is a different statement from a stale one: the first says
 * klams is down, the second that its publisher is. */
kdash_status_t kdash_korg_pulse(kdash_conn_t *c, kdash_korg_pulse_t *out);
kdash_status_t kdash_klams_status(kdash_conn_t *c, kdash_klams_status_t *out);

/* GET kdash:calendar — the tagged days (CD-30). One fixed key on the central
 * stem, one round trip. KDASH_ABSENT means no publisher has written it, or it
 * is not schema-valid; KDASH_UNAVAIL means the endpoint did not answer. A
 * caller that gets either keeps drawing its LAST GOOD record: an unreadable or
 * old calendar is never a reason to blank tags that rarely change. Staleness
 * is kdash_calendar_covers() against today's local date. */
kdash_status_t kdash_calendar(kdash_conn_t *c, kdash_calendar_t *out);

/* GET kdash:agents — the last 24 hours of agent sessions as bars (CD-31). One
 * fixed key on the central stem, one round trip. KDASH_ABSENT means no
 * publisher has written it, or it is not schema-valid; KDASH_UNAVAIL means the
 * endpoint did not answer. Judge `ts` with kdash_cadence_stale(), and draw a
 * bar's right edge with kdash_agents_bar_end(). The record is ~34 KB, so a
 * caller on a small stack holds it statically. */
kdash_status_t kdash_agents(kdash_conn_t *c, kdash_agents_t *out);

/* GET kdash:signal:panel -- the-signal's panel in kpidash's footer rotation
 * (CD-35). One fixed key on the central stem, one round trip. KDASH_ABSENT
 * means no writer has written it, or it is not schema-valid (or longer than
 * 16 KB); KDASH_UNAVAIL means the endpoint did not answer. Judge `ts` with
 * kdash_cadence_stale(); a stale record is drawn still and dim, never blanked.
 * The struct is ~90 KB, so hold it statically. */
kdash_status_t kdash_signal_panel(kdash_conn_t *c, kdash_signal_panel_t *out);

/* ---- the claude family --------------------------------------------------
 *
 * These live at their OWN endpoint (CD-7), so they need a handle opened on
 * `&KDASH_STEM_CLAUDE` — not the one the kpidash readers run on, even though
 * both stems answer the same host:port today:
 *
 *   kdash_conn_t *cc = kdash_conn_new(&(kdash_conn_opts_t){
 *       .app = "kpidash", .stem = &KDASH_STEM_CLAUDE});
 *
 * Handles are independent by design (kdash_conn.h), so a claude endpoint that
 * is down never costs the kpidash panel a thing.
 *
 * All three are ts-owned: nothing is filtered by age here. Derive display
 * state with kdash_claude_sessions_refresh() and judge the limits gauges with
 * kdash_claude_limits_stale() — both in kdash_payload.h, both pure.
 */

/* SCAN claude:session:*, then HGETALL each key that survives the grammar.
 * Returns the count written, or -1 when the endpoint was unreachable; 0 means
 * "reachable, nobody has Claude open", which is a different thing to say.
 * `skipped` counts keys the grammar rejected plus hashes their schema did —
 * a session whose hash carries no `status` is the common one, and it is a
 * legitimate transient rather than a fault (see kdash_parse_claude_session).
 * Returns the count written, or -1 when unreachable — including a mid-list
 * drop, which zeroes `out` and leaves `*skipped` 0 (see the counted-reader
 * rule above).
 *
 * `disp` is left zeroed; call kdash_claude_sessions_refresh() to derive it and
 * order the rows. */
int kdash_claude_sessions(kdash_conn_t *c, kdash_claude_session_t *out, int max,
                          int *skipped);

/* HGETALL claude:limits — one shared key, no TTL. KDASH_ABSENT covers "nobody
 * has published usage" and "the hash is there but not schema-valid" alike. */
kdash_status_t kdash_claude_limits(kdash_conn_t *c, kdash_claude_limits_t *out);

/* LRANGE claude:recent 0 max-1 — newest first, as the writer's LPUSH leaves
 * it. Returns the count written, or -1 when unreachable; `skipped` counts
 * elements their schema rejected. The writer owns the cap (rules.md): this
 * reader never trims the list. */
int kdash_claude_recent(kdash_conn_t *c, kdash_claude_recent_t *out, int max,
                        int *skipped);

#endif /* KDASH_FEED_H */
