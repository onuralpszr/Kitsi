// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gravatar.h"

#include <QCryptographicHash>

namespace Gravatar {

QString urlForEmail(const QString &email)
{
    const QString normalised = email.trimmed().toLower();
    if (normalised.isEmpty() || !normalised.contains(QLatin1Char('@'))) {
        return QString();
    }

    // Gravatar hashes the trimmed, lower cased address. It has moved from MD5 to
    // SHA-256 and still accepts both; the newer one is what to send.
    const QString hash
        = QString::fromLatin1(QCryptographicHash::hash(normalised.toUtf8(), QCryptographicHash::Sha256).toHex());

    // d=404 rather than a generated placeholder: if there is no picture we would
    // rather know, and draw the person's initials ourselves.
    return QStringLiteral("https://www.gravatar.com/avatar/%1?d=404&s=256").arg(hash);
}

QString pictureFor(const QString &email, const QString &avatarUrl)
{
    if (!avatarUrl.isEmpty()) {
        return avatarUrl;
    }
    return urlForEmail(email);
}

}
