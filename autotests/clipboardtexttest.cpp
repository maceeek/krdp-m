// SPDX-FileCopyrightText: 2026 KRdp-M contributors
// SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL

#include <QTest>

#include "ClipboardText_p.h"

using namespace KRdp;
using namespace Qt::StringLiterals;

class ClipboardTextTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testWithUnixLineEnds_data();
    void testWithUnixLineEnds();
};

void ClipboardTextTest::testWithUnixLineEnds_data()
{
    QTest::addColumn<QString>("clientText");
    QTest::addColumn<QString>("expected");

    QTest::newRow("empty") << u""_s << u""_s;
    QTest::newRow("one line") << u"echo hello"_s << u"echo hello"_s;
    QTest::newRow("Windows") << u"#!/bin/bash\r\necho hello\r\n"_s << u"#!/bin/bash\necho hello\n"_s;
    QTest::newRow("Linux") << u"one\ntwo\n"_s << u"one\ntwo\n"_s;
    QTest::newRow("mixed") << u"one\r\ntwo\nthree"_s << u"one\ntwo\nthree"_s;
    QTest::newRow("empty lines") << u"one\r\n\r\n\r\ntwo"_s << u"one\n\n\ntwo"_s;
    QTest::newRow("CR on its own") << u"10 %\r20 %\r"_s << u"10 %\r20 %\r"_s;
    QTest::newRow("unicode") << u"Příliš žluťoučký\r\nkůň 😀\r\n"_s << u"Příliš žluťoučký\nkůň 😀\n"_s;
}

void ClipboardTextTest::testWithUnixLineEnds()
{
    QFETCH(QString, clientText);
    QFETCH(QString, expected);

    QCOMPARE(withUnixLineEnds(clientText), expected);
}

QTEST_GUILESS_MAIN(ClipboardTextTest)

#include "clipboardtexttest.moc"
