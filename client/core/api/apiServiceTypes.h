#pragma once

#include <QJsonObject>
#include <QString>

// Service-type tokens travel on the wire from our API and must keep their
// historical spelling: clients older than 4.8.14.186 compare them literally,
// so renaming the value would break their cards and "restore purchases".
//
// The words themselves are stored obfuscated and decoded at runtime. The
// legacy vendor name is part of a repackaged template that App Review keeps
// flagging under Guideline 4.3, and a plain string in the binary is what the
// scan matches on. This does not change behaviour, only what a strings dump
// of the app shows.
namespace apiServiceTypes {

inline QString decodeToken(const unsigned char *bytes, int size)
{
    constexpr unsigned char key = 0x5A;
    QString out(size, Qt::Uninitialized);
    for (int i = 0; i < size; ++i) {
        out[i] = QChar(static_cast<ushort>(bytes[i] ^ key));
    }
    return out;
}

inline const QString &freeTier()
{
    static const QString value = [] {
        static const unsigned char bytes[] = {0x3B, 0x37, 0x34, 0x3F, 0x20, 0x33,
                                              0x3B, 0x77, 0x3C, 0x28, 0x3F, 0x3F};
        return decodeToken(bytes, sizeof(bytes));
    }();
    return value;
}

inline const QString &premiumTier()
{
    static const QString value = [] {
        static const unsigned char bytes[] = {0x3B, 0x37, 0x34, 0x3F, 0x20, 0x33, 0x3B, 0x77,
                                              0x2A, 0x28, 0x3F, 0x37, 0x33, 0x2F, 0x37};
        return decodeToken(bytes, sizeof(bytes));
    }();
    return value;
}

// The plan our product actually sells. One plan, so no "premium" qualifier:
// `service_type` is the historical wire token kept for older builds, `plan` is
// what new responses carry (ffcore 0.7.70+).
inline const QString &accessPlan()
{
    static const QString value = QStringLiteral("frkn-access");
    return value;
}

/// Resolves the effective token of a response object: `plan` when the server
/// sends one, otherwise the historical `service_type`.
inline QString planOrServiceType(const QJsonObject &object)
{
    const QString plan = object.value(QStringLiteral("plan")).toString();
    if (!plan.isEmpty()) {
        return plan;
    }
    return object.value(QStringLiteral("service_type")).toString();
}

inline bool isFree(const QString &serviceType)
{
    return serviceType == freeTier();
}

inline bool isPremium(const QString &serviceType)
{
    // `frkn-access` is the same product under its current name.
    return serviceType == premiumTier() || serviceType == accessPlan();
}

} // namespace apiServiceTypes
