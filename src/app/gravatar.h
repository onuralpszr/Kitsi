// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QString>

/**
 * Where to find somebody's picture, given what they told us about themselves.
 *
 * Jitsi publishes an avatar address, an email address, or neither. An address of
 * its own is used as given; an email is turned into a Gravatar the same way the web
 * client does it, so the two clients show the same face for the same person. With
 * neither, there is no picture and the interface falls back to initials.
 */
namespace Gravatar {

/** The Gravatar for @p email, or an empty string when there is no address. */
QString urlForEmail(const QString &email);

/** The picture to show, preferring an address the person published themselves. */
QString pictureFor(const QString &email, const QString &avatarUrl);

}
