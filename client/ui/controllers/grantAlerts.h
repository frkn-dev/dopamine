#ifndef GRANTALERTS_H
#define GRANTALERTS_H

#include <QDateTime>
#include <QLocale>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Grant-aware evaluation of what is running out on a subscription.
//
// A subscription holds several grants at once (Standard term, Super Duper
// traffic package, a premium slot) and each one has its own plan, its own term
// and its own quota. The plate on the home screen is built from the worst of
// them — never from the row-level legacy `limit_bytes`, which says nothing
// about a plan whose quota is unlimited.
//
// The thresholds are the owner's rule: a grant warns when it has less than
// 3 days left, or when its package has less than 10 % left — but that 10 %
// counts only up to a gigabyte, so a big package warns at 1 GiB left rather
// than at «10 % of 15 GiB».
namespace grantAlerts {

inline QString alertText(const QString &ru, const QString &en)
{
    const bool russian = QLocale::system().name().startsWith(QLatin1String("ru"));
    return russian ? ru : en;
}

// The banner works from the row map, so it needs the same numbers the row
// carried from the api — not text.
struct AlertCandidate
{
    int severity = 0;
    QString kind;      // trafficFull | traffic90 | expirySoon | expired
    QString id;
    int daysLeft = -1;
    int percent = -1;
    qint64 bytesLeft = -1;
    QString planTitle;
    QString key;
    QString notifyTitle;
    QString notifyBody;
};

// How little of a package counts as «almost out»: 10 % of it, but never more
// than a gigabyte. A 1 GiB package warns at 100 MB, a 15 GiB one at 1 GiB —
// «10 % of 15 GiB» would keep nudging a user who still has 1.4 GB to burn.
inline qint64 trafficWarnThreshold(qint64 limit)
{
    return qMin<qint64>(limit / 10, 1024LL * 1024 * 1024);
}

// The plate has two lines at most: the traffic package and the term. They are
// evaluated apart so a spent Super Duper package and a Standard ending in two
// days are both shown instead of the worse one hiding the other.
struct AlertSet
{
    AlertCandidate traffic; // trafficFull | traffic90
    AlertCandidate term;    // expired | expirySoon
};

// Every live grant of the dialed subscription is judged on its own: its own
// plan, its own term, its own quota. The worst of each class wins. This is what
// keeps a Standard term (30 days, no quota) from being read through the
// row-level legacy limit_bytes, and gives a Super Duper package its own warning.
inline AlertSet evaluateGrants(const QVariantList &rows, const QString &activeId, const QDateTime &now)
{
    AlertSet worst;

    auto consider = [&worst](const AlertCandidate &c) {
        if (c.severity <= 0) {
            return;
        }
        AlertCandidate &slot = c.kind.startsWith(QLatin1String("traffic")) ? worst.traffic
                                                                          : worst.term;
        if (c.severity > slot.severity) {
            slot = c;
        }
    };

    // Плашка говорит только про ту подписку, которую приложение набирает.
    // В списке серверов, кроме неё, живут вручную добавленные конфиги и серверы
    // прошлых подписок — без этого фильтра баннер показывал «100% пакета
    // использовано» и «214 дней осталось» из подписки, к которой пользователь
    // сейчас не подключён (реальный случай 24.12: новый триал + старые конфиги).
    QVariantList scoped;
    if (!activeId.isEmpty()) {
        for (const QVariant &entry : rows) {
            if (entry.toMap().value(QStringLiteral("id")).toString() == activeId) {
                scoped.append(entry);
            }
        }
    }
    if (scoped.isEmpty()) {
        scoped = rows;
    }

    for (const QVariant &entry : scoped) {
        const QVariantMap row = entry.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        const QString rowPlanTitle = row.value(QStringLiteral("planTitle")).toString();

        QVariantList grants = row.value(QStringLiteral("grants")).toList();
        const bool fromRow = grants.isEmpty();
        if (fromRow) {
            // An api that did not send the peers access list: fall back on the
            // row-level numbers so the banner is never worse than before.
            QVariantMap g;
            g[QStringLiteral("planTitle")] = rowPlanTitle;
            g[QStringLiteral("expiresAt")] = row.value(QStringLiteral("expiresAt"));
            g[QStringLiteral("trafficLimit")] = row.value(QStringLiteral("isVolumePackage")).toBool()
                    ? row.value(QStringLiteral("trafficLimit"))
                    : QVariant(qint64(-1));
            g[QStringLiteral("usedBytes")] = row.value(QStringLiteral("usedBytes"));
            grants.append(g);
        }

        for (const QVariant &gv : grants) {
            const QVariantMap grant = gv.toMap();
            const QString planTitle = grant.value(QStringLiteral("planTitle")).toString();
            const QString planLabel = planTitle.isEmpty() ? rowPlanTitle : planTitle;
            // The api names a plan-less (legacy) grant «Доступ» — that is not a
            // plan a user would recognise, so it stays out of the text.
            const QString tag = planLabel == QLatin1String("Доступ") ? QString() : planLabel;
            const qint64 limit = grant.value(QStringLiteral("trafficLimit")).toLongLong();
            const qint64 used = grant.value(QStringLiteral("usedBytes")).toLongLong();
            const QDateTime expiresAt = grant.value(QStringLiteral("expiresAt")).toDateTime();
            // Two grants of the same plan must not silence each other: the
            // key carries what identifies the grant (quota, term).
            const QString grantKey = id + QLatin1Char(':') + tag + QLatin1Char(':')
                    + (limit > 0 ? QString::number(limit) : QStringLiteral("-")) + QLatin1Char(':')
                    + (expiresAt.isValid() ? expiresAt.toString(Qt::ISODate) : QStringLiteral("-"));

            if (limit > 0) {
                const qint64 remaining = limit - used;
                const int percent = static_cast<int>((used * 100) / limit);
                AlertCandidate c;
                c.id = id;
                c.planTitle = tag;
                c.percent = percent;
                c.bytesLeft = qMax<qint64>(0, remaining);
                if (remaining <= 0
                    || (fromRow && row.value(QStringLiteral("trafficExhausted")).toBool())) {
                    c.severity = 2;
                    c.kind = QStringLiteral("trafficFull");
                    c.percent = 100;
                    c.key = QStringLiteral("traffic-full:") + grantKey;
                    c.notifyTitle = tag.isEmpty()
                            ? alertText(QStringLiteral("Трафик пакета закончился"),
                                        QStringLiteral("Package traffic used up"))
                            : alertText(QStringLiteral("Трафик «%1» закончился").arg(tag),
                                        QStringLiteral("%1 traffic used up").arg(tag));
                    c.notifyBody = alertText(
                            QStringLiteral("Докупите трафик, чтобы продолжить пользоваться VPN."),
                            QStringLiteral("Buy more traffic to keep using the VPN."));
                } else if (remaining < trafficWarnThreshold(limit)) {
                    c.severity = 1;
                    c.kind = QStringLiteral("traffic90");
                    c.key = QStringLiteral("traffic-low:") + grantKey;
                    c.notifyTitle = tag.isEmpty()
                            ? alertText(QStringLiteral("Трафик пакета почти закончился"),
                                        QStringLiteral("Package traffic is almost out"))
                            : alertText(QStringLiteral("Трафик «%1» почти закончился").arg(tag),
                                        QStringLiteral("%1 traffic is almost out").arg(tag));
                    c.notifyBody = alertText(
                            QStringLiteral("Осталось меньше 10% пакета."),
                            QStringLiteral("Less than 10% of the package left."));
                }
                if (c.severity > 0) {
                    consider(c);
                }
            }

            // Term grant: three days of warning is enough to renew without
            // losing a day, and the last day is the loud one.
            if (expiresAt.isValid()) {
                const qint64 seconds = now.secsTo(expiresAt);
                const int days = static_cast<int>((seconds + 86399) / 86400);
                const qint64 leftBytes = limit > 0 ? qMax<qint64>(0, limit - used) : -1;
                AlertCandidate c;
                c.id = id;
                c.planTitle = tag;
                c.bytesLeft = leftBytes;
                if (seconds <= 0) {
                    c.severity = 2;
                    c.kind = QStringLiteral("expired");
                    c.daysLeft = 0;
                    c.key = QStringLiteral("expired:") + grantKey;
                    c.notifyTitle = alertText(QStringLiteral("Подписка закончилась"),
                                              QStringLiteral("Subscription ended"));
                    c.notifyBody = alertText(
                            QStringLiteral("Продлите подписку, чтобы вернуть доступ."),
                            QStringLiteral("Renew to get access back."));
                    consider(c);
                } else if (days <= 3) {
                    c.severity = days <= 1 ? 2 : 1;
                    c.kind = QStringLiteral("expirySoon");
                    c.daysLeft = days;
                    c.key = QStringLiteral("expiry:") + grantKey;
                    c.notifyTitle = alertText(QStringLiteral("Подписка скоро закончится"),
                                              QStringLiteral("Subscription ends soon"));
                    c.notifyBody = alertText(
                            QStringLiteral("Осталось дней: %1. Продлите заранее.").arg(days),
                            QStringLiteral("%1 day(s) left. Renew in advance.").arg(days));
                    consider(c);
                }
            }
        }

        // A spent quota revokes its grant, and a revoked grant is gone from the
        // access list — so the exhausted package itself often has no grant to
        // read. The subscription endpoint still knows, in `traffic_exhausted`.
        if (!fromRow && row.value(QStringLiteral("trafficExhausted")).toBool()) {
            const QString label = rowPlanTitle == QLatin1String("Доступ") ? QString() : rowPlanTitle;
            AlertCandidate c;
            c.id = id;
            c.severity = 2;
            c.kind = QStringLiteral("trafficFull");
            c.percent = 100;
            c.planTitle = label;
            c.key = QStringLiteral("traffic-full:") + id;
            c.notifyTitle = label.isEmpty()
                    ? alertText(QStringLiteral("Трафик пакета закончился"),
                                QStringLiteral("Package traffic used up"))
                    : alertText(QStringLiteral("Трафик «%1» закончился").arg(label),
                                QStringLiteral("%1 traffic used up").arg(label));
            c.notifyBody = alertText(
                    QStringLiteral("Докупите трафик, чтобы продолжить пользоваться VPN."),
                    QStringLiteral("Buy more traffic to keep using the VPN."));
            consider(c);
        }
    }

    return worst;
}

} // namespace grantAlerts

#endif // GRANTALERTS_H
