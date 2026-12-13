/**
 * @file kdash_dump.c
 * The toy consumer from WI #1743's acceptance criterion: render every schema'd
 * family from its own home, knowing no key grammar, no SCAN, and no hiredis.
 * It is also the only exercise the khlenv socket path and the connection
 * handle get outside a live homelab — run it on any fleet host:
 *
 *   ./build/kdash_dump                       # discover the endpoints via khlenv
 *   KDASH_CENTRAL_REDIS=rpi53:6379 ./build/kdash_dump    # pin the central one
 *   KDASH_CLAUDE_REDIS=rpi53:6379 ./build/kdash_dump     # pin the claude one
 *   KDASH_PANEL_HOST=rpidash2 ./build/kdash_dump          # another panel's command
 *
 * TWO handles, two stems (CD-4/CD-7): the kpidash families resolve
 * KDASH_CENTRAL_REDIS and the claude family resolves KDASH_CLAUDE_REDIS. They
 * answer the same host:port today and are still kept apart here on purpose —
 * a dump that quietly read `claude:*` through the central stem would look
 * right and prove nothing. An argv[1] endpoint override applies to the central
 * handle only, for the same reason; pin the claude one through its own stem.
 *
 * REDISCLI_AUTH supplies the password (CD-2). Read-only throughout (CD-5).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "kdash/kdash.h"

#define MAX_HOSTS    32
#define MAX_SERVICES 64
#define MAX_ZONES    16
#define MAX_SESSIONS 32
#define MAX_RECENT   20

static void print_endpoint(kdash_conn_t *c, const char *stem) {
    char host[KDASH_ENDPOINT_MAX] = "";
    int port = 0;
    /* Force a resolve+connect so the endpoint below is the one actually in
     * use rather than the handle's uninitialised guess. */
    bool up = kdash_conn_ensure(c);
    kdash_endpoint_status_t st = kdash_conn_endpoint(c, host, sizeof(host), &port);

    switch (st) {
    case KDASH_EP_NONE:
        printf("%-20s khlenv holds an explicit null — deliberately none\n", stem);
        return;
    case KDASH_EP_INVALID:
        printf("%-20s resolved to something unusable\n", stem);
        return;
    case KDASH_EP_UNRESOLVED:
        /* This stem has no compiled-in default, so it would rather resolve
         * nothing than send a dashboard to a guess (CD-4). */
        printf("%-20s unresolved — khlenv answered nothing and this stem has "
               "no default\n",
               stem);
        return;
    case KDASH_EP_OK:
        printf("%-20s %s:%d (%s)\n", stem, host, port,
               up ? "connected" : "unreachable");
        return;
    }
}

static void dump_clients(kdash_conn_t *c, long long now) {
    char hosts[MAX_HOSTS][KDASH_TOKEN_MAX];
    int skipped = 0;
    int n = kdash_clients(c, hosts, MAX_HOSTS, &skipped);

    printf("\n== clients (kpidash:clients) ==\n");
    if (n < 0) {
        printf("  unavailable\n");
        return;
    }
    printf("  %d host(s)%s\n", n, skipped ? " (some members skipped)" : "");

    for (int i = 0; i < n; i++) {
        printf("  %-16s", hosts[i]);

        /* The expiring feeds answer freshness by absence: a present key is a
         * live publisher, full stop. No window arithmetic. */
        kdash_health_t h;
        switch (kdash_health(c, hosts[i], &h)) {
        case KDASH_OK:
            printf(" health=up(%llds ago)", (long long)kdash_age_s(h.last_seen_ts, now));
            break;
        case KDASH_ABSENT:
            printf(" health=offline");
            break;
        case KDASH_UNAVAIL:
            printf(" health=?");
            break;
        }

        kdash_telemetry_t t;
        if (kdash_telemetry(c, hosts[i], &t) == KDASH_OK) {
            printf("  cpu=%.0f%% ram=%.0f/%.0fMB", t.cpu_pct, t.ram_used_mb,
                   t.ram_total_mb);
            if (t.has_gpu)
                printf(" gpu=%.0f%%", t.gpu_compute_pct);
            if (t.ndisks)
                printf(" disks=%d", t.ndisks);
        }

        kdash_dev_telemetry_t d;
        if (kdash_dev_telemetry(c, hosts[i], &d) == KDASH_OK)
            printf("  dev=%.0f%%", d.cpu_pct);

        printf("\n");
    }
}

static void dump_services(kdash_conn_t *c, long long now) {
    kdash_service_t svcs[MAX_SERVICES];
    int skipped = 0;
    int n = kdash_services(c, svcs, MAX_SERVICES, &skipped);

    printf("\n== services (kpidash:services:*:*) ==\n");
    if (n < 0) {
        printf("  unavailable\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        /* ts-owned: the reader owns the window, so the panel decides what
         * stale looks like. */
        bool stale = kdash_ts_stale(svcs[i].ts, now, KDASH_SERVICES_WINDOW_S);
        printf("  %-20s %-10s %-9s %s%s\n", svcs[i].name,
               svcs[i].host[0] ? svcs[i].host : "(no host)",
               kdash_service_state_str(svcs[i].state), svcs[i].text,
               stale ? "  [stale]" : "");
        /* Multi-line layout (CD-32), when the publisher sent one. */
        if (svcs[i].has_title || svcs[i].span != 1)
            printf("    title=\"%s\" span=%d\n", svcs[i].title, svcs[i].span);
        for (int j = 0; j < svcs[i].n_lines; j++) {
            const kdash_service_line_t *ln = &svcs[i].lines[j];
            printf("    | %c%c ", "MSL"[ln->size], "CLR"[ln->align]);
            if (ln->has_color)
                printf("#%06x ", (unsigned)ln->color);
            printf("%s\n", ln->t);
        }
    }
    printf("  %d card(s), %d skipped\n", n, skipped);
}

static void dump_apttemps(kdash_conn_t *c, long long now) {
    kdash_apttemps_t zones[MAX_ZONES];
    int skipped = 0;
    int n = kdash_apttemps(c, zones, MAX_ZONES, &skipped);

    printf("\n== apartment temperatures (kpidash:apttemps:*) ==\n");
    if (n < 0) {
        printf("  unavailable\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        bool stale = kdash_ts_stale(zones[i].ts, now, KDASH_APTTEMPS_WINDOW_S);
        printf("  %-12s %5.1f F  %3.0f%% RH%s\n",
               zones[i].label[0] ? zones[i].label : zones[i].zone,
               zones[i].temp_f, zones[i].humidity_pct, stale ? "  [stale]" : "");
    }
    printf("  %d zone(s), %d skipped\n", n, skipped);
}

/* The three control feeds (CD-17, CD-22). Addressed per panel with no
 * discovery set to walk, so these read the keys with THIS host's name on them,
 * which is what a real dashboard does. `KDASH_PANEL_HOST` looks at another
 * panel's instead — the useful case from a build host, since the panel being
 * commanded is usually not the one you are sitting at. */
static void panel_host(char *out, size_t outsz) {
    out[0] = '\0';
    const char *pinned = getenv("KDASH_PANEL_HOST");
    if (pinned && pinned[0]) {
        snprintf(out, outsz, "%s", pinned);
    } else if (gethostname(out, outsz) != 0) {
        out[0] = '\0';
    }
    /* gethostname() may not terminate on truncation. */
    out[outsz - 1] = '\0';
}

/* acted_ts 0 throughout — a fresh process has acted on nothing, which is
 * exactly the state a panel is in when it boots. */
static const char *would_act(double ts, long long now) {
    return kdash_cmd_actionable(ts, 0, now, KDASH_PANEL_WINDOW_S)
               ? "  [a booting panel would act on this]"
               : "  [outside the window — a booting panel would ignore it]";
}

static void dump_panel(kdash_conn_t *c, long long now) {
    char host[KDASH_TOKEN_MAX];
    panel_host(host, sizeof(host));

    printf("\n== panel control (kdash:panel|panelmode|panelshot:%s) ==\n",
           host[0] ? host : "?");
    if (!host[0]) {
        printf("  no host to ask about\n");
        return;
    }

    kdash_panel_t p;
    switch (kdash_panel(c, host, &p)) {
    case KDASH_UNAVAIL:
        printf("  panel:     unavailable\n");
        break;
    case KDASH_ABSENT:
        /* Distinct from unavailable on purpose: nobody has ever commanded this
         * panel, which is not a fault and not a reason to render anything. */
        printf("  panel:     no command\n");
        break;
    case KDASH_OK:
        printf("  panel:     want=%s  issued %llds ago%s\n",
               kdash_panel_want_str(p.want), kdash_age_s(p.ts, now),
               would_act(p.ts, now));
        break;
    }

    /* Each verb keeps its own acted stamp, so each is judged on its own —
     * which is the whole reason they are separate keys (CD-22). */
    kdash_panelmode_t m;
    switch (kdash_panelmode(c, host, &m)) {
    case KDASH_UNAVAIL:
        printf("  panelmode: unavailable\n");
        break;
    case KDASH_ABSENT:
        printf("  panelmode: no command\n");
        break;
    case KDASH_OK:
        printf("  panelmode: mode=%s  %d setting(s)%s  issued %llds ago%s\n",
               m.mode, m.settings_count,
               m.settings_truncated ? " (truncated)" : "",
               kdash_age_s(m.ts, now), would_act(m.ts, now));
        for (int i = 0; i < m.settings_count; i++)
            printf("               %s = %s\n", m.settings[i].name,
                   m.settings[i].value);
        if (m.settings_skipped)
            printf("               %d setting(s) skipped by the contract\n",
                   m.settings_skipped);
        break;
    }

    kdash_panelshot_t s;
    switch (kdash_panelshot(c, host, &s)) {
    case KDASH_UNAVAIL:
        printf("  panelshot: unavailable\n");
        break;
    case KDASH_ABSENT:
        printf("  panelshot: no command\n");
        break;
    case KDASH_OK:
        printf("  panelshot: path=%s  issued %llds ago%s\n",
               s.path[0] ? s.path : "(the panel's default)",
               kdash_age_s(s.ts, now), would_act(s.ts, now));
        break;
    }
}

/* The claude family, on its own handle at its own stem. Three feeds, two of
 * them Redis HASHes rather than JSON documents — which the consumer never has
 * to know, because the readers hand back the same kind of struct either way. */
static void dump_claude(kdash_conn_t *c, long long now) {
    kdash_claude_session_t sessions[MAX_SESSIONS];
    int skipped = 0;
    int n = kdash_claude_sessions(c, sessions, MAX_SESSIONS, &skipped);

    printf("\n== claude sessions (claude:session:*) ==\n");
    if (n < 0) {
        printf("  unavailable\n");
    } else {
        /* Derive display state and order the rows. The library answers "which
         * of these needs me most"; what that looks like on a screen is the
         * panel's business (CD-16). */
        kdash_claude_sessions_refresh(sessions, n, now, KDASH_CLAUDE_IDLE_S,
                                      KDASH_CLAUDE_STALE_S);
        for (int i = 0; i < n; i++) {
            const kdash_claude_session_t *s = &sessions[i];
            printf("  %-9s %-12s %-16s %llds ago", kdash_claude_disp_str(s->disp),
                   s->host, s->project[0] ? s->project : "(none)",
                   kdash_age_s(s->ts, now));
            if (s->model[0])
                printf("  %s", s->model);
            if (s->title[0])
                printf("  \"%s\"", s->title);
            printf("\n");
        }
        printf("  %d session(s), %d skipped\n", n, skipped);
    }

    printf("\n== claude usage limits (claude:limits) ==\n");
    kdash_claude_limits_t l;
    switch (kdash_claude_limits(c, &l)) {
    case KDASH_UNAVAIL:
        printf("  unavailable\n");
        break;
    case KDASH_ABSENT:
        printf("  nobody has published usage\n");
        break;
    case KDASH_OK: {
        /* Each gauge is judged against its OWN stamp — the whole point of the
         * scoped set carrying one. */
        bool stale = kdash_claude_limits_stale(&l, now, KDASH_CLAUDE_LIMITS_GRACE_S,
                                               KDASH_CLAUDE_LIMITS_STALE_S);
        if (l.five_hour_none) /* CD-29: the source has no five-hour window */
            printf("  five-hour  none    seven-day %5.1f%%   (observed %llds ago%s)\n",
                   l.seven_day_pct, kdash_age_s(l.updated_at, now),
                   stale ? ", STALE" : "");
        else
            printf("  five-hour %5.1f%%   seven-day %5.1f%%   (observed %llds ago%s)\n",
                   l.five_hour_pct, l.seven_day_pct,
                   kdash_age_s(l.updated_at, now), stale ? ", STALE" : "");
        if (l.scoped_valid) {
            bool sstale = kdash_claude_limits_scoped_stale(
                &l, now, KDASH_CLAUDE_LIMITS_GRACE_S, KDASH_CLAUDE_LIMITS_STALE_S);
            printf("  scoped %-8s %5.1f%%%s   (observed %llds ago%s)\n",
                   l.scoped_model, l.scoped_pct, l.scoped_active ? " *" : "  ",
                   kdash_age_s(l.scoped_updated_at, now), sstale ? ", STALE" : "");
        } else {
            printf("  no model-scoped window published\n");
        }
        break;
    }
    }

    kdash_claude_recent_t recent[MAX_RECENT];
    skipped = 0;
    n = kdash_claude_recent(c, recent, MAX_RECENT, &skipped);

    printf("\n== claude recent (claude:recent) ==\n");
    if (n < 0) {
        printf("  unavailable\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        printf("  %-12s %-16s %llds ago", recent[i].host, recent[i].project,
               kdash_age_s(recent[i].ended_ts, now));
        if (recent[i].dur_s > 0)
            printf("  ran %llds", (long long)recent[i].dur_s);
        if (recent[i].title[0])
            printf("  \"%s\"", recent[i].title);
        printf("\n");
    }
    printf("  %d entry(s), %d skipped\n", n, skipped);
}

/* The two status feeds (CD-28). Cadence-declared: each record says how often
 * its writer means to write, and the reader adds its own grace. */
static void dump_status(kdash_conn_t *c, long long now) {
    printf("\n== status feeds (kdash:korg:pulse, kdash:klams:status) ==\n");

    kdash_korg_pulse_t k;
    switch (kdash_korg_pulse(c, &k)) {
    case KDASH_UNAVAIL:
        printf("  korg:  unavailable\n");
        break;
    case KDASH_ABSENT:
        printf("  korg:  no record\n");
        break;
    case KDASH_OK:
        printf("  korg:  %d open in %d project(s)  awaiting=%d active=%d "
               "queued=%d  top=%s %d  history=%d day(s)%s\n",
               k.open, k.projects, k.awaiting, k.active, k.queued,
               k.by_project_count ? k.by_project[0].name : "-",
               k.by_project_count ? k.by_project[0].open : 0, k.history_count,
               kdash_cadence_stale(k.ts, k.expected_refresh_s, now,
                                   KDASH_CADENCE_GRACE_S)
                   ? "  [stale]"
                   : "");
        break;
    }

    kdash_klams_status_t s;
    switch (kdash_klams_status(c, &s)) {
    case KDASH_UNAVAIL:
        printf("  klams: unavailable\n");
        break;
    case KDASH_ABSENT:
        printf("  klams: no record\n");
        break;
    case KDASH_OK:
        printf("  klams: %s %s  knowledge=%lld  %d scanner(s), %d subsystem(s)%s\n",
               kdash_klams_health_str(s.health),
               s.version[0] ? s.version : "(no version)", s.knowledge,
               s.scanners_count, s.subsystems_count,
               kdash_cadence_stale(s.ts, s.expected_refresh_s, now,
                                   KDASH_CADENCE_GRACE_S)
                   ? "  [stale]"
                   : "");
        for (int i = 0; i < s.scanners_count; i++)
            printf("         scanner %-8s wrote %llds ago  ran %s\n",
                   s.scanners[i].name,
                   s.scanners[i].last_wrote_at > 0
                       ? kdash_age_s(s.scanners[i].last_wrote_at, now)
                       : -1LL,
                   s.scanners[i].last_ran_at > 0 ? "known" : "unknown");
        break;
    }
}

/* The tagged-days feed (CD-30). Its staleness is the window, not `ts`: today
 * is taken in America/Los_Angeles, the zone the feed's dates are in, because
 * this host's clock is UTC. */
static void dump_calendar(kdash_conn_t *c, long long now) {
    printf("\n== calendar (kdash:calendar) ==\n");

    char today[KDASH_DATE_MAX] = "";
    time_t t = (time_t)now;
    struct tm tm;
    setenv("TZ", "America/Los_Angeles", 1);
    tzset();
    if (localtime_r(&t, &tm))
        strftime(today, sizeof(today), "%Y-%m-%d", &tm);

    kdash_calendar_t cal;
    switch (kdash_calendar(c, &cal)) {
    case KDASH_UNAVAIL:
        printf("  unavailable\n");
        return;
    case KDASH_ABSENT:
        printf("  no record\n");
        return;
    case KDASH_OK:
        break;
    }
    printf("  %s..%s  %d day(s), %d skipped%s  today %s %s%s\n", cal.from,
           cal.to, cal.days_count, cal.days_skipped,
           cal.days_truncated ? " [truncated]" : "", today,
           kdash_calendar_covers(&cal, today) ? "covered" : "NOT COVERED [stale]",
           kdash_cadence_stale(cal.ts, cal.expected_refresh_s, now,
                               KDASH_CADENCE_GRACE_S)
               ? "  [old ts]"
               : "");
    for (int i = 0; i < cal.days_count; i++) {
        const kdash_calendar_day_t *d = &cal.days[i];
        printf("    %s%s%s%s%s%s%s%s\n", d->date, d->off ? "  off" : "",
               d->holiday[0] ? "  holiday=" : "", d->holiday,
               d->special[0] ? "  special=" : "", d->special,
               d->short_label[0] ? "  short=" : "", d->short_label);
    }
    printf("  %d range(s), %d skipped%s\n", cal.ranges_count,
           cal.ranges_skipped, cal.ranges_truncated ? " [truncated]" : "");
    for (int i = 0; i < cal.ranges_count; i++) {
        const kdash_calendar_range_t *r = &cal.ranges[i];
        printf("    %s..%s  %s%s%s%s\n", r->start, r->end,
               kdash_calendar_range_kind_str(r->kind),
               r->label[0] ? "  label=" : "", r->label,
               kdash_calendar_range(&cal, today, NULL) == r ? "  [today]" : "");
    }
}

/* The agent-session timeline (CD-31). Bars print with the right edge the
 * card would draw (kdash_agents_bar_end), as minutes before now. */
static void dump_agents(kdash_conn_t *c, long long now) {
    printf("\n== agents (kdash:agents) ==\n");

    static kdash_agents_t ag; /* ~21 KB */
    switch (kdash_agents(c, &ag)) {
    case KDASH_UNAVAIL:
        printf("  unavailable\n");
        return;
    case KDASH_ABSENT:
        printf("  no record\n");
        return;
    case KDASH_OK:
        break;
    }
    printf("  %d bar(s), %d skipped%s, %d link(s) dropped, window %.0fh%s\n",
           ag.bars_count, ag.bars_skipped,
           ag.bars_truncated ? " [truncated]" : "", ag.parents_dropped,
           ag.window_s / 3600,
           kdash_cadence_stale(ag.ts, ag.expected_refresh_s, now,
                               KDASH_CADENCE_GRACE_S)
               ? "  [stale]"
               : "");
    for (int i = 0; i < ag.bars_count; i++) {
        const kdash_agent_bar_t *b = &ag.bars[i];
        double end = kdash_agents_bar_end(&ag, b, now);
        printf("    %-15s %-7s -%5.0fm..-%4.0fm  %s%s%s%s%s\n", b->host,
               kdash_agent_state_str(b->state), (now - b->start) / 60,
               (now - end) / 60, b->name, b->overseer ? "  [overseer]" : "",
               b->shipped ? "  [shipped]" : "",
               b->parent_index >= 0 ? "  under " : "",
               b->parent_index >= 0 ? ag.bars[b->parent_index].name : "");
    }
}

/* the-signal's panel (CD-35): the words, and the scene's shape -- layers and
 * how many of each primitive. Drawing it is kpidash's job. */
static void dump_signal(kdash_conn_t *c, long long now) {
    printf("\n== signal panel (kdash:signal:panel) ==\n");

    static kdash_signal_panel_t sp; /* ~90 KB */
    switch (kdash_signal_panel(c, &sp)) {
    case KDASH_UNAVAIL:
        printf("  unavailable\n");
        return;
    case KDASH_ABSENT:
        printf("  no record\n");
        return;
    case KDASH_OK:
        break;
    }
    printf("  %s  #%06x  %s  waiting=%d%s\n", sp.title, (unsigned)sp.accent,
           sp.act, sp.waiting,
           kdash_cadence_stale(sp.ts, sp.expected_refresh_s, now,
                               KDASH_CADENCE_GRACE_S)
               ? "  [stale]"
               : "");
    if (sp.headline_label[0] || sp.headline_value[0])
        printf("  %s %s  %s\n", sp.headline_label, sp.headline_value,
               sp.headline_note);
    if (sp.has_gauge)
        printf("  gauge %.2f of %.0f%s\n", sp.gauge_at, sp.gauge_of,
               sp.gauge_clamped ? "  [clamped]" : "");
    if (sp.has_log)
        printf("  log [%s] %s\n", sp.log_kind, sp.log_text);
    printf("  scene %s every %d ms: %d layer(s), %d skipped%s; %d line(s), "
           "%d ring(s), %d dot list(s), %d text(s); %d primitive(s) skipped%s\n",
           sp.scene_id, sp.redraw_ms, sp.layers_count, sp.layers_skipped,
           sp.layers_truncated ? " [truncated]" : "", sp.lines_count,
           sp.rings_count, sp.dots_count, sp.texts_count, sp.prims_skipped,
           sp.prims_truncated ? " [truncated]" : "");
}

int main(int argc, char **argv) {
    kdash_conn_opts_t opts = {.app = "kdash-dump"}; /* .stem NULL -> central */
    if (argc > 1)
        opts.host = argv[1]; /* explicit endpoint override, for a quick probe */

    kdash_conn_t *c = kdash_conn_new(&opts);
    /* The claude family's own handle. Independent by construction, so a claude
     * endpoint that is down costs the kpidash half of this dump nothing. */
    kdash_conn_opts_t claude_opts = {.app = "kdash-dump",
                                     .stem = &KDASH_STEM_CLAUDE};
    kdash_conn_t *cc = kdash_conn_new(&claude_opts);
    if (!c || !cc) {
        fprintf(stderr, "kdash_conn_new failed\n");
        kdash_conn_free(c);
        kdash_conn_free(cc);
        return 1;
    }

    long long now = (long long)time(NULL);
    print_endpoint(c, KDASH_CENTRAL_STEM);
    print_endpoint(cc, KDASH_CLAUDE_STEM);
    dump_clients(c, now);
    dump_services(c, now);
    dump_apttemps(c, now);
    dump_panel(c, now);
    dump_status(c, now);
    dump_calendar(c, now);
    dump_agents(c, now);
    dump_signal(c, now);
    dump_claude(cc, now);

    /* A dashboard would render "unavailable" here and carry on; a CLI can be
     * blunter about it. Either way nothing crashed and nothing blocked. */
    int rc = (kdash_conn_reachable(c) && kdash_conn_reachable(cc)) ? 0 : 2;
    kdash_conn_free(c);
    kdash_conn_free(cc);
    return rc;
}
