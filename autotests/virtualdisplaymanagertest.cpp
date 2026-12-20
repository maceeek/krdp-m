// SPDX-FileCopyrightText: 2026 KRdp-M contributors
// SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <cstdlib>
#include <libxcvt/libxcvt.h>

#include <KConfigGroup>
#include <KSharedConfig>

#include <kscreen/backendmanager_p.h>
#include <kscreen/config.h>
#include <kscreen/getconfigoperation.h>
#include <kscreen/mode.h>
#include <kscreen/output.h>
#include <kscreen/setconfigoperation.h>

#include <AbstractSession.h>

#include "VirtualDisplayManager.h"

using namespace Qt::StringLiterals;

namespace
{
class FakeSession : public KRdp::AbstractSession
{
public:
    explicit FakeSession(const QString &outputName)
        : m_outputName(outputName)
    {
        setVirtualMonitor({u"krdp"_s, QSize(1280, 720), 1.0});
    }

    void start() override
    {
    }
    void sendEvent(const std::shared_ptr<QEvent> &) override
    {
    }
    QString virtualOutputName() const override
    {
        return m_outputName;
    }

private:
    QString m_outputName;
};

KScreen::ConfigPtr currentConfig()
{
    auto operation = new KScreen::GetConfigOperation();
    operation->exec();
    return operation->config();
}

KScreen::OutputPtr output(const KScreen::ConfigPtr &config, const QString &name)
{
    const auto outputs = config->outputs();
    for (const auto &output : outputs) {
        if (output->name() == name) {
            return output;
        }
    }
    return {};
}

QSize currentSize(const KScreen::OutputPtr &output)
{
    return output->currentMode() ? output->currentMode()->size() : QSize();
}
}

class VirtualDisplayManagerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void testExclusive();
    void testExtend();
    void testResize();
    void testCustomResize_data();
    void testCustomResize();
    void testLocalTakeover();
    void testMonitorEnabledExternally();
    void testRestoreAfterCrash();
    void testRestoreUnusableLayout();
    void testReturnAfterDisconnect();
    void testSanitizeSize();
    void testSanitizedSizesMatchCvt();
    void testMonitorNames();
    void testMultipleMonitors_data();
    void testMultipleMonitors();
    void testExternalOutput();
    void testExternalOutputWithSession_data();
    void testExternalOutputWithSession();
    void testForeignVirtualOutputUntouched();
    void testExternalOutputAppears();
    void testKWinAppliesStoredExclusiveSetup();
    void testKWinRestoresSetupWhenExternalGoes();
    void testNewSessionAfterTakeoverWithExternal();
    void testExternalHardwareOutput();
    void testEndedSessionReleasedWhileExclusive();
    void testRestoreWithoutSavedLayout();

private:
    void useExternalFixture();
};

void VirtualDisplayManagerTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    qputenv("KSCREEN_BACKEND", "Fake");
    qputenv("KSCREEN_BACKEND_INPROCESS", "1");
    qputenv("KSCREEN_LOGGING", "false");
}

void VirtualDisplayManagerTest::init()
{
    // Start every test from the configuration in the json file.
    KScreen::BackendManager::instance()->shutdownBackend();
    KScreen::BackendManager::instance()->setBackendArgs({{u"TEST_DATA"_s, QFINDTESTDATA("data/exclusive.json")}});

    auto stateConfig = KSharedConfig::openStateConfig(u"krdp-serverstaterc"_s);
    stateConfig->deleteGroup(u"SavedDisplayLayout"_s);
    stateConfig->sync();
}

void VirtualDisplayManagerTest::useExternalFixture()
{
    KScreen::BackendManager::instance()->shutdownBackend();
    KScreen::BackendManager::instance()->setBackendArgs({{u"TEST_DATA"_s, QFINDTESTDATA("data/external.json")}});
}

namespace
{
void setBackendConfig(const KScreen::ConfigPtr &config)
{
    KScreen::BackendManager::instance()->setConfig(config);
    auto operation = new KScreen::SetConfigOperation(config);
    QVERIFY(operation->exec());
}

// Like KWin when the program that created the output closes its stream.
void removeOutput(const QString &name)
{
    auto config = currentConfig()->clone();
    config->removeOutput(output(config, name)->id());
    setBackendConfig(config);
}

QByteArray savedLayout()
{
    auto stateConfig = KSharedConfig::openStateConfig(u"krdp-serverstaterc"_s);
    stateConfig->reparseConfiguration();
    return stateConfig->group(u"SavedDisplayLayout"_s).readEntry("Outputs", QByteArray());
}

/**
 * Takes the external output out of the configuration, so a test can add it
 * later, as well as Virtual-krdp. Returns the external output. The user keeps
 * HDMI-A-1 turned off.
 */
KScreen::OutputPtr withoutVirtualOutputs()
{
    auto config = currentConfig()->clone();
    auto sunshine = output(config, u"Virtual-sunshine"_s)->clone();
    config->removeOutput(output(config, u"Virtual-sunshine"_s)->id());
    config->removeOutput(output(config, u"Virtual-krdp"_s)->id());
    output(config, u"HDMI-A-1"_s)->setEnabled(false);
    setBackendConfig(config);
    return sunshine;
}
}

void VirtualDisplayManagerTest::cleanup()
{
    KScreen::BackendManager::instance()->shutdownBackend();
}

void VirtualDisplayManagerTest::testExclusive()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);

    QTRY_VERIFY(manager.isExclusive());
    QVERIFY(VirtualDisplayManager::hasSavedLayout());

    auto config = currentConfig();
    QVERIFY(!output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(config, u"HDMI-A-1"_s)->isEnabled());
    auto virtualOutput = output(config, u"Virtual-krdp"_s);
    QVERIFY(virtualOutput->isEnabled());
    QCOMPARE(virtualOutput->pos(), QPoint(0, 0));
    QCOMPARE(virtualOutput->priority(), 1u);

    // The last session ending restores the physical outputs as they were.
    QSignalSpy exclusiveSpy(&manager, &VirtualDisplayManager::exclusiveChanged);
    QPointer<KRdp::AbstractSession> released = session.get();
    manager.removeSession(std::move(session));
    QTRY_COMPARE(exclusiveSpy.count(), 1);
    QCOMPARE(exclusiveSpy.first().first().toBool(), false);
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());
    // The session (and so its virtual output) is only released afterwards.
    QTRY_VERIFY(!released);

    config = currentConfig();
    auto internal = output(config, u"eDP-1"_s);
    auto external = output(config, u"HDMI-A-1"_s);
    QVERIFY(internal->isEnabled());
    QVERIFY(external->isEnabled());
    QCOMPARE(internal->pos(), QPoint(0, 0));
    QCOMPARE(external->pos(), QPoint(1920, 0));
    QCOMPARE(currentSize(external), QSize(2560, 1440));
    QCOMPARE(internal->priority(), 1u);
    QCOMPARE(external->priority(), 2u);
}

void VirtualDisplayManagerTest::testExtend()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Extend);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1920, 1080), 1.0);

    // The virtual output gets resized, the physical outputs stay untouched.
    QTRY_COMPARE(currentSize(output(currentConfig(), u"Virtual-krdp"_s)), QSize(1920, 1080));
    auto config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
    QVERIFY(!manager.isExclusive());
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());
}

void VirtualDisplayManagerTest::testResize()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());

    // A mode the output already has gets selected.
    manager.requestLayout(session.get(), QSize(1920, 1080), 1.0);
    QTRY_COMPARE(currentSize(output(currentConfig(), u"Virtual-krdp"_s)), QSize(1920, 1080));

    // Otherwise a custom mode gets added, which KWin turns into a real mode.
    // Widths are rounded down for CVT, heights for the encoder.
    manager.requestLayout(session.get(), QSize(1601, 901), 1.5);
    QTRY_VERIFY(!output(currentConfig(), u"Virtual-krdp"_s)->customModes().isEmpty());
    auto virtualOutput = output(currentConfig(), u"Virtual-krdp"_s);
    QCOMPARE(virtualOutput->customModes().first().size, QSize(1600, 900));
    QCOMPARE(virtualOutput->customModes().first().refreshRate, 60.0f);
    QTRY_COMPARE(output(currentConfig(), u"Virtual-krdp"_s)->scale(), 1.5);

    // Resizing must not give the physical outputs back.
    QVERIFY(manager.isExclusive());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testCustomResize_data()
{
    QTest::addColumn<VirtualDisplayManager::Mode>("mode");
    QTest::addColumn<QSize>("requested");
    QTest::addColumn<QSize>("expected");

    QTest::newRow("exclusive-1650") << VirtualDisplayManager::Mode::Exclusive << QSize(1650, 1064) << QSize(1648, 1064);
    QTest::newRow("extend-1650") << VirtualDisplayManager::Mode::Extend << QSize(1650, 1064) << QSize(1648, 1064);
    QTest::newRow("exclusive-1366") << VirtualDisplayManager::Mode::Exclusive << QSize(1366, 768) << QSize(1366, 768);
    QTest::newRow("cvt-rounds-up") << VirtualDisplayManager::Mode::Exclusive << QSize(1360, 768) << QSize(1352, 768);
    QTest::newRow("odd-dimensions") << VirtualDisplayManager::Mode::Exclusive << QSize(1651, 1065) << QSize(1648, 1064);
}

void VirtualDisplayManagerTest::testCustomResize()
{
    QFETCH(VirtualDisplayManager::Mode, mode);
    QFETCH(QSize, requested);
    QFETCH(QSize, expected);

    VirtualDisplayManager manager;
    manager.setMode(mode);
    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_COMPARE(output(currentConfig(), u"Virtual-krdp"_s)->pos(), mode == VirtualDisplayManager::Mode::Exclusive ? QPoint() : QPoint(4480, 0));

    // Add a custom mode, switch to fullscreen, then return to the window.
    const QList<QSize> requests{requested, QSize(1920, 1200), requested};
    const QList<QSize> expectedSizes{expected, QSize(1920, 1200), expected};
    for (int i = 0; i < requests.size(); ++i) {
        manager.requestLayout(session.get(), requests[i], 1.0);
        QTRY_VERIFY(currentSize(output(currentConfig(), u"Virtual-krdp"_s)) == expectedSizes[i]
                    || (!output(currentConfig(), u"Virtual-krdp"_s)->customModes().isEmpty()
                        && output(currentConfig(), u"Virtual-krdp"_s)->customModes().first().size.height() == expectedSizes[i].height()));

        // The Fake backend only stores the request. Model KWin's publication
        // of a generated mode using the same CVT generator as KWin. Its
        // size and refresh rate may differ from the request. The old
        // mode stays active until the manager selects the new one.
        if (currentSize(output(currentConfig(), u"Virtual-krdp"_s)) != expectedSizes[i]) {
            auto config = currentConfig()->clone();
            auto virtualOutput = output(config, u"Virtual-krdp"_s);
            auto info = virtualOutput->customModes().first();
            const std::unique_ptr<libxcvt_mode_info, decltype(&std::free)> cvt(
                libxcvt_gen_mode_info(info.size.width(), info.size.height(), info.refreshRate, false, false),
                &std::free);
            QVERIFY(cvt);
            info.size = QSize(cvt->hdisplay, cvt->vdisplay);
            info.refreshRate = cvt->vrefresh;
            virtualOutput->setCustomModes({info});
            KScreen::ModePtr generated(new KScreen::Mode);
            generated->setId(QString::number(100 + i));
            generated->setSize(info.size);
            generated->setRefreshRate(info.refreshRate);
            auto modes = virtualOutput->modes();
            modes.insert(generated->id(), generated);
            virtualOutput->setModes(modes);
            // Publish the backend's newly available modes before validating
            // configurations which select one of them.
            KScreen::BackendManager::instance()->setConfig(config);
            auto operation = new KScreen::SetConfigOperation(config);
            QVERIFY(operation->exec());
        }

        QTRY_COMPARE_WITH_TIMEOUT(currentSize(output(currentConfig(), u"Virtual-krdp"_s)), expectedSizes[i], 3000);
        QCOMPARE(manager.isExclusive(), mode == VirtualDisplayManager::Mode::Exclusive);
        QCOMPARE(output(currentConfig(), u"eDP-1"_s)->isEnabled(), mode != VirtualDisplayManager::Mode::Exclusive);
        QCOMPARE(output(currentConfig(), u"HDMI-A-1"_s)->isEnabled(), mode != VirtualDisplayManager::Mode::Exclusive);
    }
}

void VirtualDisplayManagerTest::testLocalTakeover()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());

    manager.returnToLocalDisplays();
    QTRY_VERIFY(!manager.isExclusive());
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());

    // The remote session continues on its virtual monitor next to the
    // physical ones.
    auto config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
    auto virtualOutput = output(config, u"Virtual-krdp"_s);
    QVERIFY(virtualOutput->isEnabled());
    QCOMPARE(virtualOutput->pos(), QPoint(1920 + 2560, 0));
    QCOMPARE(virtualOutput->priority(), 3u);

    // And does not take the physical outputs again when it resizes.
    manager.requestLayout(session.get(), QSize(1920, 1080), 1.0);
    QTRY_COMPARE(currentSize(output(currentConfig(), u"Virtual-krdp"_s)), QSize(1920, 1080));
    QTest::qWait(500);
    QVERIFY(!manager.isExclusive());
    QVERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());

    // Once all sessions are gone, the next one is exclusive again.
    manager.removeSession(std::move(session));
    auto next = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(next.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());
}

void VirtualDisplayManagerTest::testMonitorEnabledExternally()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());

    // Someone at the computer turns a monitor on, e.g. by plugging it in or
    // with kscreen-doctor. We must not fight that.
    QTest::qWait(3500);
    auto config = currentConfig();
    output(config, u"HDMI-A-1"_s)->setEnabled(true);
    auto operation = new KScreen::SetConfigOperation(config);
    QVERIFY(operation->exec());

    QTRY_VERIFY(!manager.isExclusive());
    config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
    QVERIFY(output(config, u"Virtual-krdp"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testRestoreAfterCrash()
{
    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    {
        VirtualDisplayManager manager;
        manager.setMode(VirtualDisplayManager::Mode::Exclusive);
        manager.addSession(session.get(), QSize(1280, 720), 1.0);
        QTRY_VERIFY(manager.isExclusive());
        // Destroyed without restoring, like a crash would.
    }
    QVERIFY(VirtualDisplayManager::hasSavedLayout());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());

    VirtualDisplayManager manager;
    QSignalSpy finishedSpy(&manager, &VirtualDisplayManager::restoreFinished);
    manager.restoreSavedLayout();
    QVERIFY(finishedSpy.wait());
    QCOMPARE(finishedSpy.first().first().toBool(), true);
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());

    auto config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
    QCOMPARE(output(config, u"HDMI-A-1"_s)->pos(), QPoint(1920, 0));

    // Nothing to do the second time.
    QSignalSpy secondSpy(&manager, &VirtualDisplayManager::restoreFinished);
    manager.restoreSavedLayout();
    QVERIFY(secondSpy.wait());
    QCOMPARE(secondSpy.first().first().toBool(), true);
}

void VirtualDisplayManagerTest::testRestoreUnusableLayout()
{
    // A layout saved while the physical outputs were already off, e.g. as KWin
    // turned them off when the virtual output appeared.
    auto config = currentConfig();
    output(config, u"eDP-1"_s)->setEnabled(false);
    output(config, u"HDMI-A-1"_s)->setEnabled(false);
    auto operation = new KScreen::SetConfigOperation(config);
    QVERIFY(operation->exec());

    auto group = KSharedConfig::openStateConfig(u"krdp-serverstaterc"_s)->group(u"SavedDisplayLayout"_s);
    group.writeEntry("Outputs", R"([{"name":"eDP-1","enabled":false},{"name":"HDMI-A-1","enabled":false}])"_ba);
    group.sync();

    // Falls back to enabling the physical outputs, and gets done with that.
    VirtualDisplayManager manager;
    QSignalSpy finishedSpy(&manager, &VirtualDisplayManager::restoreFinished);
    manager.restoreSavedLayout();
    QVERIFY(finishedSpy.wait());
    QCOMPARE(finishedSpy.first().first().toBool(), true);
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());

    config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testReturnAfterDisconnect()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());

    // Someone at the computer right after the last session ended.
    manager.removeSession(std::move(session));
    manager.returnToLocalDisplays();
    QTRY_VERIFY(!manager.isExclusive());
    QTRY_VERIFY(!VirtualDisplayManager::hasSavedLayout());
    QVERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());

    // That is not a takeover of the next session.
    auto next = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(next.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testSanitizeSize()
{
    VirtualDisplayManager manager;
    QCOMPARE(manager.sanitizeSize(QSize(1920, 1080)), QSize(1920, 1080));
    QCOMPARE(manager.sanitizeSize(QSize(1366, 767)), QSize(1360, 766));
    QCOMPARE(manager.sanitizeSize(QSize(1650, 1064)), QSize(1648, 1064));
    QCOMPARE(manager.sanitizeSize(QSize(1366, 768)), QSize(1366, 768));
    QCOMPARE(manager.sanitizeSize(QSize(1360, 768)), QSize(1352, 768));
    QCOMPARE(manager.sanitizeSize(QSize(100, 50)), QSize(200, 200));
    QCOMPARE(manager.sanitizeSize(QSize(7680, 4320)), QSize(4096, 4096));
    manager.setMaximumSize(QSize(2560, 1440));
    QCOMPARE(manager.sanitizeSize(QSize(3840, 2160)), QSize(2560, 1440));
    manager.setMaximumSize(QSize(1655, 1065));
    QCOMPARE(manager.sanitizeSize(QSize(1920, 1200)), QSize(1648, 1064));
    manager.setMaximumSize(QSize(1360, 768));
    QCOMPARE(manager.sanitizeSize(QSize(1920, 1080)), QSize(1352, 768));
}

void VirtualDisplayManagerTest::testSanitizedSizesMatchCvt()
{
    VirtualDisplayManager manager;
    manager.setMaximumSize(QSize(8192, 8192));
    for (int width = 200; width <= 8192; width += 2) {
        for (int height : {200, 768, 1064, 1200, 2160, 8192}) {
            const auto size = manager.sanitizeSize(QSize(width, height));
            const std::unique_ptr<libxcvt_mode_info, decltype(&std::free)> cvt(libxcvt_gen_mode_info(size.width(), size.height(), 60.0f, false, false),
                                                                               &std::free);
            QVERIFY(cvt);
            QCOMPARE(QSize(cvt->hdisplay, cvt->vdisplay), size);
            QVERIFY(size.width() >= 200 && size.width() <= width);
            QVERIFY(size.height() >= 200 && size.height() <= height);
            QCOMPARE(size.width() % 2, 0);
            QCOMPARE(size.height() % 2, 0);
            QCOMPARE(manager.sanitizeSize(size), size);
        }
    }
}

void VirtualDisplayManagerTest::testMonitorNames()
{
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    QCOMPARE(manager.allocateMonitorName(), u"krdp"_s);

    auto first = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(first.get(), QSize(1280, 720), 1.0);
    QCOMPARE(manager.allocateMonitorName(), u"krdp-2"_s);

    // Still taken while the session is kept alive for restoring the outputs.
    manager.removeSession(std::move(first));
    QCOMPARE(manager.allocateMonitorName(), u"krdp-2"_s);
    QTRY_COMPARE(manager.allocateMonitorName(), u"krdp"_s);
}

void VirtualDisplayManagerTest::testMultipleMonitors_data()
{
    QTest::addColumn<VirtualDisplayManager::Mode>("mode");
    // Where the monitors of the client start.
    QTest::addColumn<QPoint>("origin");

    QTest::newRow("exclusive") << VirtualDisplayManager::Mode::Exclusive << QPoint(0, 0);
    // Next to the physical monitor.
    QTest::newRow("extend") << VirtualDisplayManager::Mode::Extend << QPoint(1920, 0);
}

void VirtualDisplayManagerTest::testMultipleMonitors()
{
    QFETCH(VirtualDisplayManager::Mode, mode);
    QFETCH(QPoint, origin);

    KScreen::BackendManager::instance()->shutdownBackend();
    KScreen::BackendManager::instance()->setBackendArgs({{u"TEST_DATA"_s, QFINDTESTDATA("data/multimonitor.json")}});

    VirtualDisplayManager manager;
    manager.setMode(mode);

    // Two monitors of one client side by side.
    int client = 0;
    auto first = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    auto second = std::make_unique<FakeSession>(u"Virtual-krdp-2"_s);
    manager.addSession(first.get(), QSize(1280, 1024), 1.0, &client, QPoint(0, 0));
    manager.addSession(second.get(), QSize(1024, 768), 1.0, &client, QPoint(1280, 0));

    QTRY_COMPARE(output(currentConfig(), u"Virtual-krdp-2"_s)->pos(), origin + QPoint(1280, 0));
    auto config = currentConfig();
    QCOMPARE(output(config, u"Virtual-krdp"_s)->pos(), origin);
    QCOMPARE(output(config, u"eDP-1"_s)->isEnabled(), mode != VirtualDisplayManager::Mode::Exclusive);
    QVERIFY(output(config, u"Virtual-krdp"_s)->isEnabled());
    QVERIFY(output(config, u"Virtual-krdp-2"_s)->isEnabled());
    QVERIFY(output(config, u"Virtual-krdp"_s)->priority() < output(config, u"Virtual-krdp-2"_s)->priority());

    // The client moves its second monitor below the first one.
    manager.requestLayout(second.get(), QSize(1024, 768), 1.0, QPoint(0, 1024));
    QTRY_COMPARE(output(currentConfig(), u"Virtual-krdp-2"_s)->pos(), origin + QPoint(0, 1024));
    QCOMPARE(output(currentConfig(), u"Virtual-krdp"_s)->pos(), origin);

    manager.removeSession(std::move(first));
    manager.removeSession(std::move(second));
    QTRY_VERIFY(!VirtualDisplayManager::hasSavedLayout());
    QTRY_VERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testExternalOutput()
{
    useExternalFixture();
    removeOutput(u"Virtual-krdp"_s);
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    QSignalSpy externalSpy(&manager, &VirtualDisplayManager::externalOutputChanged);
    manager.setExternalOutputs({u"Virtual-sunshine"_s});

    // An external output alone turns the physical outputs off.
    QTRY_VERIFY(manager.isExclusive());
    QVERIFY(manager.hasExternalOutput());
    QCOMPARE(externalSpy.count(), 1);
    QVERIFY(VirtualDisplayManager::hasSavedLayout());
    auto config = currentConfig();
    QVERIFY(!output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(config, u"HDMI-A-1"_s)->isEnabled());
    auto external = output(config, u"Virtual-sunshine"_s);
    QVERIFY(external->isEnabled());
    QCOMPARE(external->pos(), QPoint(0, 0));
    QCOMPARE(currentSize(external), QSize(1920, 1200));

    // And they come back once it is gone.
    removeOutput(u"Virtual-sunshine"_s);
    QTRY_VERIFY(!manager.isExclusive());
    QVERIFY(!manager.hasExternalOutput());
    QTRY_VERIFY(!VirtualDisplayManager::hasSavedLayout());
    config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
    QCOMPARE(output(config, u"HDMI-A-1"_s)->pos(), QPoint(1920, 0));
}

void VirtualDisplayManagerTest::testExternalOutputWithSession_data()
{
    QTest::addColumn<bool>("sessionEndsFirst");
    QTest::newRow("session ends first") << true;
    QTest::newRow("external output goes first") << false;
}

void VirtualDisplayManagerTest::testExternalOutputWithSession()
{
    QFETCH(bool, sessionEndsFirst);

    useExternalFixture();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u"Virtual-sunshine"_s});
    QTRY_VERIFY(manager.isExclusive());

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);

    // Both remote monitors next to each other, ours first.
    QTRY_COMPARE(output(currentConfig(), u"Virtual-sunshine"_s)->pos(), QPoint(1280, 0));
    auto config = currentConfig();
    QVERIFY(output(config, u"Virtual-krdp"_s)->isEnabled());
    QCOMPARE(output(config, u"Virtual-krdp"_s)->pos(), QPoint(0, 0));
    QVERIFY(!output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(config, u"HDMI-A-1"_s)->isEnabled());

    // The physical outputs stay off while either remote session is left.
    if (sessionEndsFirst) {
        manager.removeSession(std::move(session));
    } else {
        removeOutput(u"Virtual-sunshine"_s);
    }
    QTest::qWait(1000);
    QVERIFY(manager.isExclusive());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(currentConfig(), u"HDMI-A-1"_s)->isEnabled());

    if (sessionEndsFirst) {
        removeOutput(u"Virtual-sunshine"_s);
    } else {
        manager.removeSession(std::move(session));
    }
    QTRY_VERIFY(!manager.isExclusive());
    QTRY_VERIFY(!VirtualDisplayManager::hasSavedLayout());
    config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());
    QCOMPARE(output(config, u"HDMI-A-1"_s)->pos(), QPoint(1920, 0));
}

void VirtualDisplayManagerTest::testForeignVirtualOutputUntouched()
{
    // Without being registered, Virtual-sunshine is just some screencast.
    useExternalFixture();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);

    QTest::qWait(500);
    QVERIFY(!manager.isExclusive());
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());

    // Only the physical outputs are turned off, and only those are saved.
    auto config = currentConfig();
    QVERIFY(!output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(config, u"HDMI-A-1"_s)->isEnabled());
    QVERIFY(output(config, u"Virtual-sunshine"_s)->isEnabled());
    const auto saved = KSharedConfig::openStateConfig(u"krdp-serverstaterc"_s)->group(u"SavedDisplayLayout"_s).readEntry("Outputs", QByteArray());
    QVERIFY(!saved.contains("Virtual-sunshine"));
    QVERIFY(saved.contains("HDMI-A-1"));
}

void VirtualDisplayManagerTest::testExternalOutputAppears()
{
    // Sunshine starts while krdpserver runs, the first time ever: KWin has
    // nothing stored for this set of outputs and leaves the others alone.
    useExternalFixture();
    auto sunshine = withoutVirtualOutputs();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u" Virtual-sunshine "_s});
    QTest::qWait(500);
    QVERIFY(!manager.isExclusive());
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());

    auto config = currentConfig()->clone();
    config->addOutput(sunshine);
    setBackendConfig(config);
    QTRY_VERIFY(manager.isExclusive());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());

    removeOutput(u"Virtual-sunshine"_s);
    QTRY_VERIFY(!VirtualDisplayManager::hasSavedLayout());
    QTest::qWait(500);
    QVERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(currentConfig(), u"HDMI-A-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testKWinAppliesStoredExclusiveSetup()
{
    // Later starts: KWin stored the physical outputs off for this set of
    // outputs and turns them off itself while creating the external output.
    useExternalFixture();
    auto sunshine = withoutVirtualOutputs();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u"Virtual-sunshine"_s});
    QTest::qWait(500);

    auto config = currentConfig()->clone();
    sunshine->setPos(QPoint(0, 0));
    config->addOutput(sunshine);
    output(config, u"eDP-1"_s)->setEnabled(false);
    setBackendConfig(config);
    QTRY_VERIFY(manager.isExclusive());

    // What gets saved is the layout from before, not what KWin applied.
    const auto saved = QJsonDocument::fromJson(savedLayout()).array();
    QCOMPARE(saved.size(), 2);
    for (const auto &value : saved) {
        const auto entry = value.toObject();
        QCOMPARE(entry[u"enabled"_s].toBool(), entry[u"name"_s].toString() == u"eDP-1");
    }

    // When it is gone, KWin turns on what it stored for the physical outputs
    // alone, and the output the user keeps off stays off.
    config = currentConfig()->clone();
    config->removeOutput(output(config, u"Virtual-sunshine"_s)->id());
    output(config, u"eDP-1"_s)->setEnabled(true);
    setBackendConfig(config);
    QTRY_VERIFY(!VirtualDisplayManager::hasSavedLayout());
    QTest::qWait(500);
    QVERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(currentConfig(), u"HDMI-A-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testKWinRestoresSetupWhenExternalGoes()
{
    // Sunshine first, then RDP. When Sunshine stops, KWin applies what it
    // stored for the physical outputs with Virtual-krdp, from the end of an
    // earlier RDP session: physical outputs on. That is not someone at the
    // computer.
    useExternalFixture();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u"Virtual-sunshine"_s});
    QSignalSpy takeoverSpy(&manager, &VirtualDisplayManager::physicalOutputChangedWhileExclusive);
    QTRY_VERIFY(manager.isExclusive());

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_COMPARE(output(currentConfig(), u"Virtual-sunshine"_s)->pos(), QPoint(1280, 0));
    QTest::qWait(3500);

    auto config = currentConfig()->clone();
    config->removeOutput(output(config, u"Virtual-sunshine"_s)->id());
    output(config, u"eDP-1"_s)->setEnabled(true);
    setBackendConfig(config);

    QTRY_VERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QVERIFY(manager.isExclusive());
    QCOMPARE(takeoverSpy.count(), 0);

    // Someone turning a monitor on later still counts.
    QTest::qWait(3500);
    config = currentConfig()->clone();
    output(config, u"HDMI-A-1"_s)->setEnabled(true);
    setBackendConfig(config);
    QTRY_VERIFY(!manager.isExclusive());
    QCOMPARE(takeoverSpy.count(), 1);
}

void VirtualDisplayManagerTest::testNewSessionAfterTakeoverWithExternal()
{
    useExternalFixture();
    removeOutput(u"Virtual-krdp"_s);
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u"Virtual-sunshine"_s});
    QTRY_VERIFY(manager.isExclusive());

    // Someone at the computer takes the physical outputs back while the
    // external output stays.
    manager.returnToLocalDisplays();
    QTRY_VERIFY(!manager.isExclusive());
    QTRY_VERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QTest::qWait(500);
    QVERIFY(!manager.isExclusive());

    // The next RDP session is exclusive again. The fixture has no output for
    // it any more, so it is put back like KWin would create it.
    auto config = currentConfig()->clone();
    KScreen::OutputPtr krdp(new KScreen::Output);
    krdp->setId(3);
    krdp->setName(u"Virtual-krdp"_s);
    KScreen::ModePtr mode(new KScreen::Mode);
    mode->setId(u"31"_s);
    mode->setSize(QSize(1280, 720));
    mode->setRefreshRate(60);
    krdp->setModes({{mode->id(), mode}});
    krdp->setCurrentModeId(mode->id());
    krdp->setConnected(true);
    krdp->setEnabled(true);
    krdp->setPos(QPoint(8000, 0));
    config->addOutput(krdp);
    setBackendConfig(config);

    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());
}

void VirtualDisplayManagerTest::testExternalHardwareOutput()
{
    // An external output not named like a virtual one is never mistaken for
    // someone at the computer.
    useExternalFixture();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u"HDMI-A-1"_s});
    QTRY_VERIFY(manager.isExclusive());
    QVERIFY(!output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QVERIFY(output(currentConfig(), u"HDMI-A-1"_s)->isEnabled());

    QTest::qWait(3500);
    auto config = currentConfig()->clone();
    output(config, u"Virtual-sunshine"_s)->setPos(QPoint(7000, 0));
    setBackendConfig(config);
    QTest::qWait(1000);
    QVERIFY(manager.isExclusive());
}

void VirtualDisplayManagerTest::testEndedSessionReleasedWhileExclusive()
{
    useExternalFixture();
    VirtualDisplayManager manager;
    manager.setMode(VirtualDisplayManager::Mode::Exclusive);
    manager.setExternalOutputs({u"Virtual-sunshine"_s});
    auto session = std::make_unique<FakeSession>(u"Virtual-krdp"_s);
    QPointer<KRdp::AbstractSession> released = session.get();
    manager.addSession(session.get(), QSize(1280, 720), 1.0);
    QTRY_VERIFY(manager.isExclusive());

    // The external output keeps the physical outputs off, nothing to wait for.
    manager.removeSession(std::move(session));
    QTRY_VERIFY_WITH_TIMEOUT(!released, 2000);
    QVERIFY(manager.isExclusive());
}

void VirtualDisplayManagerTest::testRestoreWithoutSavedLayout()
{
    // All physical outputs off without a saved layout, e.g. KWin turned them
    // off for an external output while krdpserver was not running.
    auto config = currentConfig();
    output(config, u"eDP-1"_s)->setEnabled(false);
    output(config, u"HDMI-A-1"_s)->setEnabled(false);
    auto operation = new KScreen::SetConfigOperation(config);
    QVERIFY(operation->exec());
    QVERIFY(!VirtualDisplayManager::hasSavedLayout());

    {
        VirtualDisplayManager manager;
        QSignalSpy finishedSpy(&manager, &VirtualDisplayManager::restoreFinished);
        manager.restoreSavedLayout();
        QVERIFY(finishedSpy.wait());
        QCOMPARE(finishedSpy.first().first().toBool(), true);
    }
    config = currentConfig();
    QVERIFY(output(config, u"eDP-1"_s)->isEnabled());
    QVERIFY(output(config, u"HDMI-A-1"_s)->isEnabled());

    // With one of them on, the others are left alone.
    config = currentConfig();
    output(config, u"HDMI-A-1"_s)->setEnabled(false);
    operation = new KScreen::SetConfigOperation(config);
    QVERIFY(operation->exec());
    {
        VirtualDisplayManager manager;
        QSignalSpy finishedSpy(&manager, &VirtualDisplayManager::restoreFinished);
        manager.restoreSavedLayout();
        QVERIFY(finishedSpy.wait());
    }
    QVERIFY(output(currentConfig(), u"eDP-1"_s)->isEnabled());
    QVERIFY(!output(currentConfig(), u"HDMI-A-1"_s)->isEnabled());
}

QTEST_GUILESS_MAIN(VirtualDisplayManagerTest)

#include "virtualdisplaymanagertest.moc"
