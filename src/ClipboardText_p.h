// SPDX-FileCopyrightText: 2026 KRdp-M contributors
// SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL

#pragma once

#include <QString>

namespace KRdp
{

/**
 * Text of the client's clipboard with the line ends used on Linux.
 *
 * CF_UNICODETEXT ends lines with CR LF. A CR on its own is kept, it is part of
 * the text.
 */
inline QString withUnixLineEnds(QString text)
{
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    return text;
}

}
