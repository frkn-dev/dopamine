// Contract test for the grant-aware plate evaluation
// (client/ui/controllers/grantAlerts.h).
//
// The client has no unit-test harness of its own, so this is a standalone
// QtCore-only program: it compiles the very header the app uses and pins the
// rules the owner gave for the home-screen plate:
//
//   - a subscription may hold several grants with different plans, and each is
//     judged on its own (its own term, its own quota);
//   - the plate has two lines at most: the traffic package and the term — both
//     can fire at once;
//   - a grant warns at < 3 days left or < 10 % of its package left, but that
//     10 % counts only up to 1 GiB (a 15 GiB package warns at 1 GiB left);
//   - a term plan with no quota never reads as «0 MB left» off the legacy
//     row-level limit_bytes (the 2026-12-30 «30 days left · 0 MB left» bug).
//
// Build & run (macOS, Qt from the repo's toolchain):
//   QT=~/c/6.10.1/6.10.1/macos
//   clang++ -std=c++20 -fPIC tests/grant_alerts_test.cpp \
//     -I client/ui/controllers -I $QT/lib/QtCore.framework/Headers \
//     -F $QT/lib -framework QtCore -Wl,-rpath,$QT/lib \
//     -o /tmp/grant_alerts_test && /tmp/grant_alerts_test
//
// The file lives outside `client/` on purpose: `client/CMakeLists.txt` globs
// every `*.cpp` under that tree into the app target, and a second `main()`
// would break the build.

#include "grantAlerts.h"

#include <QDateTime>
#include <QDebug>
#include <QVariantList>
#include <QVariantMap>

static const qint64 GiB = 1024LL * 1024 * 1024;

static int g_failed = 0;

static void check(bool ok, const QString &name)
{
    if (!ok) {
        ++g_failed;
        qWarning().noquote() << "FAIL:" << name;
    } else {
        qInfo().noquote() << "ok:" << name;
    }
}

static QVariantMap grant(const QString &planTitle, const QDateTime &expiresAt, qint64 limit, qint64 used)
{
    QVariantMap g;
    g["planTitle"] = planTitle;
    g["expiresAt"] = expiresAt;
    g["trafficLimit"] = limit;
    g["usedBytes"] = used;
    return g;
}

// Row shape matches rowToMap(): the flattened subscription row plus `grants`.
static QVariantMap row(const QString &id, const QString &planTitle, const QDateTime &expiresAt,
                       qint64 limit, qint64 used, bool volume, const QVariantList &grants,
                       bool exhausted = false)
{
    QVariantMap r;
    r["id"] = id;
    r["planTitle"] = planTitle;
    r["expiresAt"] = expiresAt;
    r["trafficLimit"] = limit;
    r["usedBytes"] = used;
    r["isVolumePackage"] = volume;
    r["trafficExhausted"] = exhausted;
    r["grants"] = grants;
    return r;
}

int main()
{
    const QDateTime now = QDateTime::fromString(QStringLiteral("2026-12-30T00:00:00Z"), Qt::ISODate);

    // 1. The reported bug: Standard, 30 days of term, unlimited traffic, but the
    //    row still carries the legacy 1 GiB limit and the lifetime traffic is
    //    above it. The live grant has no quota, so there is nothing to warn.
    {
        const auto r = row("s1", "Standard", now.addDays(30), 1 * GiB, 1200LL * 1024 * 1024, false,
                           {grant("Standard", now.addDays(30), -1, 0)});
        const auto w = grantAlerts::evaluateGrants({r}, "s1", now);
        check(w.traffic.severity == 0 && w.term.severity == 0,
              "standard 30 days + legacy 1 GiB row limit -> no warning");
    }

    // 2. Super Duper 15 GiB with 1.4 GiB left: 90.6 % used, but 10 % of 15 GiB
    //    is 1.5 GiB — the rule caps the threshold at 1 GiB, so no warning yet.
    {
        const qint64 limit = 15 * GiB;
        const auto r = row("s2", "Super Duper", QDateTime(), limit, limit - 14 * 1024LL * 1024 * 100, true,
                           {grant("Super Duper", QDateTime(), limit, limit - 14 * 1024LL * 1024 * 100)});
        const auto w = grantAlerts::evaluateGrants({r}, "s2", now);
        check(w.traffic.severity == 0, "15 GiB package with ~1.4 GiB left -> no warning (1 GiB cap)");
    }

    // 3. Same package at 0.5 GiB left (below the 1 GiB cap): warning, tied to
    //    the Super Duper grant and showing its plan title.
    {
        const qint64 limit = 15 * GiB;
        const qint64 used = limit - GiB / 2;
        const auto r = row("s3", "Super Duper", QDateTime(), limit, used, true,
                           {grant("Super Duper", QDateTime(), limit, used)});
        const auto w = grantAlerts::evaluateGrants({r}, "s3", now);
        check(w.traffic.severity == 1 && w.traffic.kind == "traffic90",
              "15 GiB package at 0.5 GiB left -> traffic90");
        check(w.traffic.planTitle == "Super Duper", "warning carries the grant's plan title");
        check(w.traffic.bytesLeft == GiB / 2, "warning carries the grant's own balance");
        check(w.traffic.percent == static_cast<int>((used * 100) / limit),
              "percent from the grant, not the row");
        check(w.term.severity == 0, "traffic-only grant does not raise the term line");
    }

    // 4. 1 GiB package: 10 % is 100 MiB, below the cap, so the plain 10 % rule
    //    is what fires — 200 MiB left is fine, 50 MiB left is not.
    {
        const qint64 limit = 1 * GiB;
        const auto ok = row("s4", "Super Duper", QDateTime(), limit, limit - 200LL * 1024 * 1024, true,
                            {grant("Super Duper", QDateTime(), limit, limit - 200LL * 1024 * 1024)});
        check(grantAlerts::evaluateGrants({ok}, "s4", now).traffic.severity == 0,
              "1 GiB package with 200 MiB left -> no warning");
        const auto low = row("s4b", "Super Duper", QDateTime(), limit, limit - 50LL * 1024 * 1024, true,
                             {grant("Super Duper", QDateTime(), limit, limit - 50LL * 1024 * 1024)});
        check(grantAlerts::evaluateGrants({low}, "s4b", now).traffic.kind == "traffic90",
              "1 GiB package with 50 MiB left -> traffic90");
    }

    // 5. A spent package: remaining <= 0 is severity 2 whatever the math says.
    {
        const qint64 limit = 1 * GiB;
        const auto r = row("s5", "Super Duper", QDateTime(), limit, limit + 10, true,
                           {grant("Super Duper", QDateTime(), limit, limit + 10)});
        const auto w = grantAlerts::evaluateGrants({r}, "s5", now);
        check(w.traffic.severity == 2 && w.traffic.kind == "trafficFull" && w.traffic.percent == 100,
              "package spent -> trafficFull 100%");
    }

    // 6. Term grant: 3 days warns (severity 1), the last day is the loud one,
    //    an expired term is severity 2.
    {
        const auto soon = row("s6", "Standard", now.addDays(2), -1, 0, false,
                              {grant("Standard", now.addDays(2), -1, 0)});
        const auto w1 = grantAlerts::evaluateGrants({soon}, "s6", now);
        check(w1.term.severity == 1 && w1.term.kind == "expirySoon" && w1.term.daysLeft == 2,
              "term with 2 days left -> expirySoon, severity 1");
        const auto last = row("s6b", "Standard", now.addSecs(3600), -1, 0, false,
                              {grant("Standard", now.addSecs(3600), -1, 0)});
        const auto w2 = grantAlerts::evaluateGrants({last}, "s6b", now);
        check(w2.term.severity == 2 && w2.term.kind == "expirySoon" && w2.term.daysLeft == 1,
              "term with hours left -> expirySoon, severity 2");
        const auto ended = row("s6c", "Standard", now.addDays(-1), -1, 0, false,
                               {grant("Standard", now.addDays(-1), -1, 0)});
        check(grantAlerts::evaluateGrants({ended}, "s6c", now).term.kind == "expired",
              "term in the past -> expired");
        check(grantAlerts::evaluateGrants({ended}, "s6c", now).traffic.severity == 0,
              "expired term does not raise the traffic line");
    }

    // 7. Mixed subscription: Standard term (30 days, no quota) + Super Duper
    //    package with 0.5 GiB left. Only the Super Duper line fires.
    {
        const qint64 limit = 15 * GiB;
        const qint64 used = limit - GiB / 2;
        const auto r = row("s7", "Standard", now.addDays(30), 1 * GiB, 1200LL * 1024 * 1024, false,
                           {grant("Standard", now.addDays(30), -1, 0),
                            grant("Super Duper", QDateTime(), limit, used)});
        const auto w = grantAlerts::evaluateGrants({r}, "s7", now);
        check(w.traffic.kind == "traffic90" && w.traffic.planTitle == "Super Duper",
              "mixed grants: only the Super Duper grant raises the plate");
        check(w.term.severity == 0, "mixed grants: 30-day Standard term stays silent");
    }

    // 8. Both lines at once: the Standard term ends in 2 days AND the Super
    //    Duper package is spent — the plate carries two separate warnings.
    {
        const qint64 limit = 15 * GiB;
        const auto r = row("s8", "Standard", now.addDays(2), -1, 0, false,
                           {grant("Standard", now.addDays(2), -1, 0),
                            grant("Super Duper", now.addDays(2), limit, limit)});
        const auto w = grantAlerts::evaluateGrants({r}, "s8", now);
        check(w.term.kind == "expirySoon" && w.term.severity == 1,
              "two-line plate: term line fires for the 2-day Standard");
        check(w.traffic.kind == "trafficFull" && w.traffic.planTitle == "Super Duper",
              "two-line plate: traffic line fires for the spent Super Duper");
        check(w.term.key != w.traffic.key, "the two lines carry different keys");
    }

    // 9. Two grants of the same plan with different terms are two different
    //    warnings (their keys differ), so dismissing one does not silence the
    //    other; the worse term is the one shown.
    {
        const auto a = grant("Standard", now.addDays(2), -1, 0);
        const auto b = grant("Standard", now.addDays(1), -1, 0);
        const auto r = row("s9", "Standard", now.addDays(2), -1, 0, false, {a, b});
        const auto w = grantAlerts::evaluateGrants({r}, "s9", now);
        check(w.term.severity == 2 && w.term.daysLeft == 1, "two Standard grants -> the worse term wins");
        const auto r2 = row("s9", "Standard", now.addDays(2), -1, 0, false, {a});
        const auto w2 = grantAlerts::evaluateGrants({r2}, "s9", now);
        check(w.term.key != w2.term.key, "same plan, different term -> different alert keys");
    }

    // 10. A spent quota revokes its grant, so the access list no longer carries
    //     it: the subscription-level `traffic_exhausted` must still raise the
    //     traffic line on a mixed subscription.
    {
        const auto r = row("s10", "Standard", now.addDays(30), 1 * GiB, 1200LL * 1024 * 1024, false,
                           {grant("Standard", now.addDays(30), -1, 0)}, true);
        const auto w = grantAlerts::evaluateGrants({r}, "s10", now);
        check(w.traffic.severity == 2 && w.traffic.kind == "trafficFull",
              "exhausted quota with no grant left -> trafficFull from traffic_exhausted");
    }

    // 11. Legacy rows without grants keep the old behaviour: a volume package
    //     with 90 %+ used still warns; a plain term row with a legacy limit and
    //     no volume flag does not.
    {
        const qint64 limit = 15 * GiB;
        const auto vol = row("s11", "Super Duper", QDateTime(), limit, limit - GiB / 2, true, {});
        check(grantAlerts::evaluateGrants({vol}, "s11", now).traffic.kind == "traffic90",
              "legacy row (no grants), volume package low -> traffic90");
        const auto plain = row("s11b", "Standard", now.addDays(30), 1 * GiB, 1200LL * 1024 * 1024, false, {});
        const auto w = grantAlerts::evaluateGrants({plain}, "s11b", now);
        check(w.traffic.severity == 0 && w.term.severity == 0,
              "legacy row (no grants), Standard with lifetime traffic over legacy limit -> silent");
    }

    // 12. Scoping: the plate follows the subscription being dialed, not another
    //     one in the server list.
    {
        const qint64 limit = 15 * GiB;
        const auto low = row("s12a", "Super Duper", QDateTime(), limit, limit - GiB / 2, true,
                             {grant("Super Duper", QDateTime(), limit, limit - GiB / 2)});
        const auto fine = row("s12b", "Standard", now.addDays(30), -1, 0, false,
                              {grant("Standard", now.addDays(30), -1, 0)});
        const auto wb = grantAlerts::evaluateGrants({low, fine}, "s12b", now);
        check(wb.traffic.severity == 0 && wb.term.severity == 0,
              "warning of another subscription is not shown for the dialed one");
        check(grantAlerts::evaluateGrants({low, fine}, "s12a", now).traffic.severity == 1,
              "warning of the dialed subscription is shown");
    }

    if (g_failed) {
        qWarning().noquote() << g_failed << "assert(s) failed";
        return 1;
    }
    qInfo().noquote() << "all grant alert assertions passed";
    return 0;
}
