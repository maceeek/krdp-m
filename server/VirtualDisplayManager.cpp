// SPDX-FileCopyrightText: 2026 KRdp-M contributors
// SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL

#include "VirtualDisplayManager.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <libxcvt/libxcvt.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRect>

#include <KConfigGroup>
#include <KSharedConfig>

#include <kscreen/config.h>
#include <kscreen/configmonitor.h>
#include <kscreen/getconfigoperation.h>
#include <kscreen/mode.h>
#include <kscreen/output.h>
#include <kscreen/setconfigoperation.h>

#include <AbstractSession.h>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(KRDP_DISPLAYS, "org.kde.krdp.displays", QtInfoMsg)

namespace
{
// KWin prefixes the names of all outputs created for screencasting.
const QString VirtualOutputPrefix = u"Virtual-"_s;
const QString MonitorNameBase = u"krdp"_s;

// How long to wait after the last layout request from a client before
// resizing, clients send many while their window is resized.
constexpr int LayoutDebounceMs = 400;
// Give up converging on a configuration after this many applies.
constexpr int MaxAttempts = 6;
// ConfigMonitor may notify before KWin finished propagating mode changes.
constexpr int ApplySettleMs = 250;
// Keep sessions that ended alive for at most this long while waiting for
// the physical outputs to be restored.
constexpr int ReleaseTimeoutMs = 5000;
// Changes made to the outputs within this time after we applied a
// configuration are attributed to us.
constexpr int OwnChangeGraceMs = 3000;

constexpr float RefreshRate = 60.0;

KConfigGroup layoutGroup()
{
    return KSharedConfig::openStateConfig(u"krdp-serverstaterc"_s)->group(u"SavedDisplayLayout"_s);
}

QJsonArray savedOutputs()
{
    return QJsonDocument::fromJson(layoutGroup().readEntry("Outputs", QByteArray())).array();
}

KScreen::ModePtr findMode(const KScreen::OutputPtr &output, const QSize &size, float refreshRate)
{
    KScreen::ModePtr best;
    const auto modes = output->modes();
    for (const auto &mode : modes) {
        if (mode->size() != size) {
            continue;
        }
        if (!best || std::abs(mode->refreshRate() - refreshRate) < std::abs(best->refreshRate() - refreshRate)) {
            best = mode;
        }
    }
    return best;
}

bool sameScale(qreal a, qreal b)
{
    return std::abs(a - b) < 0.01;
}
}

VirtualDisplayManager::VirtualDisplayManager(QObject *parent)
    : QObject(parent)
{
    m_reconcileTimer.setSingleShot(true);
    connect(&m_reconcileTimer, &QTimer::timeout, this, &VirtualDisplayManager::reconcile);

    m_releaseTimer.setSingleShot(true);
    m_releaseTimer.setInterval(ReleaseTimeoutMs);
    connect(&m_releaseTimer, &QTimer::timeout, this, [this]() {
        if (!m_releasedSessions.empty()) {
            qCWarning(KRDP_DISPLAYS) << "Timed out waiting for the physical outputs to be restored";
            releaseSessions();
        }
    });

    m_haveSavedLayout = hasSavedLayout();
    if (m_haveSavedLayout) {
        // Left behind by a previous instance, these are the physical outputs
        // that were connected when it was saved.
        for (const auto &value : savedOutputs()) {
            m_physicalOutputsAtEntry.append(value.toObject()[u"name"_s].toString());
        }
    }

    connect(KScreen::ConfigMonitor::instance(), &KScreen::ConfigMonitor::configurationChanged, this, [this]() {
        scheduleReconcile(100);
    });

    fetchConfig();
}

VirtualDisplayManager::~VirtualDisplayManager()
{
    if (m_config) {
        KScreen::ConfigMonitor::instance()->removeConfig(m_config);
    }
}

VirtualDisplayManager::Mode VirtualDisplayManager::mode() const
{
    return m_mode;
}

void VirtualDisplayManager::setMode(Mode mode)
{
    m_mode = mode;
}

void VirtualDisplayManager::setMaximumSize(const QSize &size)
{
    if (size.isValid()) {
        m_maximumSize = size;
    }
}

void VirtualDisplayManager::setExternalOutputs(const QStringList &names)
{
    m_externalOutputs.clear();
    for (const auto &name : names) {
        if (!name.trimmed().isEmpty()) {
            m_externalOutputs.append(name.trimmed());
        }
    }
    m_attempts = 0;
    scheduleReconcile();
}

bool VirtualDisplayManager::hasExternalOutput() const
{
    if (!m_config || m_externalOutputs.isEmpty()) {
        return false;
    }
    const auto outputs = m_config->outputs();
    return std::ranges::any_of(outputs, [this](const auto &output) {
        return output->isConnected() && isExternal(output);
    });
}

bool VirtualDisplayManager::hasRemoteSessions() const
{
    return !m_displays.empty() || hasExternalOutput();
}

QSize VirtualDisplayManager::sanitizeSize(const QSize &size) const
{
    // Limits from [MS-RDPEDISP], the encoder needs even dimensions.
    const int width = std::clamp(size.width(), 200, std::min(m_maximumSize.width(), 8192));
    const int height = std::clamp(size.height(), 200, std::min(m_maximumSize.height(), 8192)) & ~1;

    // Match KWin's CVT generation before creating the monitor or advertising
    // its layout. Usually this rounds the width down to multiples of 8, but
    // CVT has exceptions such as 1366x768. If it rounds up, try a smaller
    // width so neither the request nor our configured limit is exceeded.
    for (int candidateWidth = width; candidateWidth >= 200; candidateWidth -= 8) {
        const std::unique_ptr<libxcvt_mode_info, decltype(&std::free)> mode(libxcvt_gen_mode_info(candidateWidth, height, RefreshRate, false, false),
                                                                            &std::free);
        if (!mode) {
            break;
        }
        if (mode->hdisplay <= uint32_t(width) && mode->vdisplay <= uint32_t(height)) {
            return QSize(mode->hdisplay, mode->vdisplay);
        }
    }
    return QSize(width & ~7, height);
}

QString VirtualDisplayManager::allocateMonitorName() const
{
    for (int i = 1;; ++i) {
        const QString name = i == 1 ? MonitorNameBase : MonitorNameBase + u'-' + QString::number(i);
        const QString outputName = VirtualOutputPrefix + name;
        // Sessions that are being released still have their output.
        const bool used = std::ranges::any_of(m_displays,
                                              [&outputName](const auto &display) {
                                                  return display->outputName == outputName;
                                              })
            || std::ranges::any_of(m_releasedSessions, [&outputName](const auto &session) {
                              return session->virtualOutputName() == outputName;
                          });
        if (!used) {
            return name;
        }
    }
}

void VirtualDisplayManager::addSession(KRdp::AbstractSession *session, const QSize &size, qreal scale, const void *group, const QPoint &position)
{
    auto display = std::make_unique<Display>();
    display->session = session;
    display->group = group ? group : session;
    display->position = position;
    display->pendingPosition = position;
    display->outputName = session->virtualOutputName();
    // Only the Plasma session knows the exact name of its output.
    display->prefixMatch = !display->outputName.startsWith(VirtualOutputPrefix + MonitorNameBase);
    display->size = sanitizeSize(size);
    display->scale = scale;
    display->debounce = std::make_unique<QTimer>();
    display->debounce->setSingleShot(true);
    display->debounce->setInterval(LayoutDebounceMs);

    auto rawDisplay = display.get();
    connect(display->debounce.get(), &QTimer::timeout, this, [this, rawDisplay]() {
        if (rawDisplay->pendingSize == rawDisplay->size && sameScale(rawDisplay->pendingScale, rawDisplay->scale)
            && rawDisplay->pendingPosition == rawDisplay->position) {
            return;
        }
        qCInfo(KRDP_DISPLAYS) << "Resizing virtual monitor" << rawDisplay->outputName << "to" << rawDisplay->pendingSize << "scale" << rawDisplay->pendingScale
                              << "at" << rawDisplay->pendingPosition;
        rawDisplay->size = rawDisplay->pendingSize;
        rawDisplay->scale = rawDisplay->pendingScale;
        rawDisplay->position = rawDisplay->pendingPosition;
        m_attempts = 0;
        scheduleReconcile();
    });

    if (m_displays.empty()) {
        // The first RDP session after someone at the computer took the
        // physical outputs back is exclusive again, also while an external
        // output keeps existing.
        m_localTakeover = false;
    }

    qCInfo(KRDP_DISPLAYS) << "Virtual monitor" << display->outputName << "requested at" << display->size << "scale" << scale << "position" << position << "mode"
                          << m_mode;

    m_displays.push_back(std::move(display));
    m_attempts = 0;
    scheduleReconcile();
}

void VirtualDisplayManager::requestLayout(KRdp::AbstractSession *session, const QSize &size, qreal scale, std::optional<QPoint> position)
{
    auto it = std::ranges::find_if(m_displays, [session](const auto &display) {
        return display->session == session;
    });
    if (it == m_displays.end()) {
        return;
    }

    (*it)->pendingSize = sanitizeSize(size);
    (*it)->pendingScale = scale > 0 ? scale : 1.0;
    (*it)->pendingPosition = position.value_or((*it)->position);
    (*it)->debounce->start();
}

void VirtualDisplayManager::removeSession(std::unique_ptr<KRdp::AbstractSession> session)
{
    std::erase_if(m_displays, [&session](const auto &display) {
        return !display->session || display->session == session.get();
    });

    if (!hasRemoteSessions()) {
        // The next remote session gets the exclusive mode again.
        m_localTakeover = false;
    }

    if (session) {
        m_releasedSessions.push_back(std::move(session));
        m_releaseTimer.start();
    }

    m_attempts = 0;
    scheduleReconcile();
}

bool VirtualDisplayManager::isExclusive() const
{
    return m_exclusive;
}

void VirtualDisplayManager::returnToLocalDisplays()
{
    if (!m_haveSavedLayout && !m_exclusive) {
        return;
    }

    qCInfo(KRDP_DISPLAYS) << "Returning the physical outputs to the local user";
    // Without remote sessions there is nothing to take over, only restore.
    // Otherwise the next remote session would not be exclusive.
    m_localTakeover = hasRemoteSessions();
    m_attempts = 0;
    scheduleReconcile();
}

void VirtualDisplayManager::restoreSavedLayout()
{
    m_restoreRequested = true;
    m_attempts = 0;
    scheduleReconcile();
}

bool VirtualDisplayManager::hasSavedLayout()
{
    return layoutGroup().hasKey("Outputs");
}

void VirtualDisplayManager::fetchConfig()
{
    auto operation = new KScreen::GetConfigOperation();
    connect(operation, &KScreen::ConfigOperation::finished, this, [this](KScreen::ConfigOperation *operation) {
        if (operation->hasError()) {
            qCWarning(KRDP_DISPLAYS) << "Could not read the output configuration:" << operation->errorString();
            if (m_restoreRequested) {
                m_restoreRequested = false;
                Q_EMIT restoreFinished(false);
            }
            return;
        }

        m_config = qobject_cast<KScreen::GetConfigOperation *>(operation)->config();
        KScreen::ConfigMonitor::instance()->addConfig(m_config);
        scheduleReconcile();
    });
}

void VirtualDisplayManager::scheduleReconcile(int delay)
{
    if (!m_reconcileTimer.isActive() || delay < m_reconcileTimer.remainingTime()) {
        m_reconcileTimer.start(delay);
    }
}

void VirtualDisplayManager::resolveOutputs()
{
    const auto outputs = m_config->outputs();

    for (const auto &display : m_displays) {
        if (display->outputId != -1) {
            auto output = m_config->output(display->outputId);
            if (output && output->isConnected() && output->name().startsWith(display->outputName)) {
                continue;
            }
            display->outputId = -1;
        }

        for (const auto &output : outputs) {
            if (!output->isConnected()) {
                continue;
            }
            const bool matches = display->prefixMatch ? output->name().startsWith(display->outputName) : output->name() == display->outputName;
            if (!matches) {
                continue;
            }
            const bool claimed = std::ranges::any_of(m_displays, [&output](const auto &other) {
                return other->outputId == output->id();
            });
            if (claimed) {
                continue;
            }

            qCInfo(KRDP_DISPLAYS) << "Found virtual output" << output->name();
            display->outputId = output->id();
            break;
        }
    }
}

bool VirtualDisplayManager::exclusivePending() const
{
    return m_mode == Mode::Exclusive && !m_localTakeover && !m_restoreRequested && hasRemoteSessions();
}

bool VirtualDisplayManager::wantsExclusive() const
{
    if (!exclusivePending()) {
        return false;
    }

    // Only ever disable the physical outputs once there is a virtual one to
    // show the desktop on. An external output only counts while it exists.
    if (hasExternalOutput()) {
        return true;
    }
    return std::ranges::any_of(m_displays, [](const auto &display) {
        return display->outputId != -1;
    });
}

void VirtualDisplayManager::reconcile()
{
    if (!m_config) {
        return;
    }

    const bool externalPresent = hasExternalOutput();
    if (externalPresent != m_externalPresent) {
        m_externalPresent = externalPresent;
        qCInfo(KRDP_DISPLAYS) << (externalPresent ? "External remote output appeared" : "External remote output is gone");
        if (!hasRemoteSessions()) {
            // The next remote session gets the exclusive mode again.
            m_localTakeover = false;
        }
        m_attempts = 0;
        Q_EMIT externalOutputChanged(externalPresent);
    }

    QStringList virtualOutputs;
    for (const auto &output : m_config->outputs()) {
        if (output->isConnected() && !isHardware(output)) {
            virtualOutputs.append(output->name());
        }
    }
    virtualOutputs.sort();
    if (virtualOutputs != m_virtualOutputs) {
        m_virtualOutputs = virtualOutputs;
        m_virtualOutputsChanged.start();
    }

    if (!hasRemoteSessions() && !m_haveSavedLayout) {
        const auto layout = physicalLayout(m_config);
        const bool anyEnabled = std::ranges::any_of(layout, [](const auto &value) {
            return value.toObject()[u"enabled"_s].toBool();
        });
        if (anyEnabled) {
            m_localLayout = layout;
        }
    }

    if (exclusivePending() && !m_haveSavedLayout) {
        // Save the layout before the virtual output exists. Once it gets
        // created, KWin applies the configuration it stored for this set of
        // outputs, which turns the physical outputs off if it was stored
        // during an earlier remote session.
        saveLayout(m_config);
    }
    if (m_operationInFlight) {
        // Gets rescheduled once the operation is done.
        return;
    }

    if (m_lastApply.isValid() && m_lastApply.elapsed() < ApplySettleMs) {
        scheduleReconcile(ApplySettleMs - m_lastApply.elapsed());
        return;
    }
    resolveOutputs();

    auto config = m_config->clone();
    bool changed = false;

    if (wantsExclusive()) {
        changed = applyExclusive(config);
    } else if ((m_haveSavedLayout || m_restoreRequested) && !exclusivePending()) {
        // Without a saved layout, this only turns the physical outputs on if
        // all of them are off.
        changed = applySavedLayout(config);
    } else if (m_mode != Mode::Disabled) {
        // Also while waiting for the virtual output of a new remote session,
        // the physical outputs stay as they are until it exists.
        changed = applyExtended(config);
    }

    if (applyDisplayModes(config)) {
        changed = true;
    }

    if (!changed) {
        m_attempts = 0;

        if (wantsExclusive()) {
            setExclusive(true);
            // Sessions that ended do not need to wait for the physical
            // outputs, the remaining remote sessions keep them off.
            releaseSessions();
        } else if (m_haveSavedLayout && !exclusivePending()) {
            qCInfo(KRDP_DISPLAYS) << "Physical outputs restored";
            clearSavedLayout();
        }

        if (!m_haveSavedLayout) {
            setExclusive(false);
            releaseSessions();
            if (m_restoreRequested) {
                m_restoreRequested = false;
                Q_EMIT restoreFinished(true);
            }
        }
        return;
    }

    if (++m_attempts > MaxAttempts) {
        qCWarning(KRDP_DISPLAYS) << "Giving up applying the output configuration after" << MaxAttempts << "attempts";
        for (const auto &display : m_displays) {
            const auto output = m_config->output(display->outputId);
            if (output) {
                const auto mode = output->currentMode();
                qCWarning(KRDP_DISPLAYS) << "Output did not converge:" << output->name() << "requested" << display->size << "scale" << display->scale
                                         << "actual" << (mode ? mode->size() : QSize()) << "scale" << output->scale() << "enabled" << output->isEnabled()
                                         << "position" << output->pos();
            }
        }
        // Do not stay exclusive when the physical outputs are on anyway, that
        // keeps the detection of someone at the computer armed and every
        // movement of the mouse would try again.
        const auto outputs = m_config->outputs();
        const bool physicalEnabled = std::ranges::any_of(outputs, [](const auto &output) {
            return isHardware(output) && output->isConnected() && output->isEnabled();
        });
        if (physicalEnabled) {
            if (m_haveSavedLayout && !exclusivePending()) {
                clearSavedLayout();
            }
            setExclusive(false);
        }
        releaseSessions();
        if (m_restoreRequested) {
            m_restoreRequested = false;
            Q_EMIT restoreFinished(false);
        }
        return;
    }

    apply(config);
}

bool VirtualDisplayManager::applyExclusive(const KScreen::ConfigPtr &config)
{
    bool changed = false;
    const auto outputs = config->outputs();

    if (m_exclusive && m_lastApply.isValid() && m_lastApply.elapsed() > OwnChangeGraceMs) {
        // When a virtual output appeared or disappeared, KWin applied what it
        // stored for the new set of outputs, which may have turned physical
        // outputs on. That is not someone at the computer, turn them off again.
        const bool kwinRestoredSetup = m_virtualOutputsChanged.isValid() && m_virtualOutputsChanged.elapsed() < OwnChangeGraceMs;

        // A physical output got enabled or plugged in while we are exclusive,
        // that means someone is at the computer.
        for (const auto &output : outputs) {
            // Other virtual outputs may come and go, e.g. when an application
            // starts a screencast, only react to hardware.
            if (!isHardware(output) || isExternal(output) || !output->isConnected()) {
                continue;
            }
            if ((output->isEnabled() && !kwinRestoredSetup) || !m_physicalOutputsAtEntry.contains(output->name())) {
                qCInfo(KRDP_DISPLAYS) << "Physical output" << output->name() << "changed while exclusive, returning to local displays";
                m_localTakeover = true;
                Q_EMIT physicalOutputChangedWhileExclusive();
                return m_haveSavedLayout ? applySavedLayout(config) : false;
            }
        }
    }

    for (const auto &output : outputs) {
        // Virtual outputs of other programs, e.g. of a screencast, are left
        // alone. KWin does not let us disable them anyway.
        if (isHardware(output) && !isOurs(output) && output->isConnected() && output->isEnabled()) {
            qCInfo(KRDP_DISPLAYS) << "Disabling physical output" << output->name();
            output->setEnabled(false);
            changed = true;
        }
    }

    QMap<KScreen::OutputPtr, uint32_t> priorities;
    placeVirtualOutputs(config, 0, priorities, changed);
    applyPriorities(config, priorities, changed);
    return changed;
}

bool VirtualDisplayManager::applySavedLayout(const KScreen::ConfigPtr &config)
{
    const auto saved = savedOutputs();
    const auto outputs = config->outputs();
    auto connectedOutput = [&outputs](const QString &name) -> KScreen::OutputPtr {
        auto it = std::ranges::find_if(outputs, [&name](const auto &output) {
            return output->name() == name;
        });
        return it != outputs.end() && (*it)->isConnected() ? *it : KScreen::OutputPtr();
    };

    // The saved layout is unusable when it does not enable any output that
    // is connected, e.g. the monitors were swapped while we were connected,
    // or they were already off when it was saved. Applying it would turn off
    // what the fallback below turns on, so we would never converge.
    bool usable = false;
    for (const auto &value : saved) {
        const auto entry = value.toObject();
        if (entry[u"enabled"_s].toBool() && connectedOutput(entry[u"name"_s].toString())) {
            usable = true;
            break;
        }
    }

    bool changed = false;
    QRect physicalGeometry;
    // Saved priorities, used to restore the order of the outputs.
    QList<std::pair<int, KScreen::OutputPtr>> savedPriorities;

    if (usable) {
        for (const auto &value : saved) {
            const auto entry = value.toObject();
            const auto output = connectedOutput(entry[u"name"_s].toString());
            if (!output) {
                continue;
            }

            const bool enabled = entry[u"enabled"_s].toBool();
            if (output->isEnabled() != enabled) {
                output->setEnabled(enabled);
                changed = true;
            }
            if (!enabled) {
                continue;
            }

            const QPoint pos(entry[u"x"_s].toInt(), entry[u"y"_s].toInt());
            if (output->pos() != pos) {
                output->setPos(pos);
                changed = true;
            }

            const QSize size(entry[u"width"_s].toInt(), entry[u"height"_s].toInt());
            if (auto mode = findMode(output, size, entry[u"refreshRate"_s].toDouble()); mode && output->currentModeId() != mode->id()) {
                output->setCurrentModeId(mode->id());
                changed = true;
            }

            const qreal scale = entry[u"scale"_s].toDouble(1.0);
            if (!sameScale(output->scale(), scale)) {
                output->setScale(scale);
                changed = true;
            }

            savedPriorities.append({entry[u"priority"_s].toInt(), output});

            physicalGeometry |= QRect(pos, config->logicalSizeForOutputInt(*output));
        }
    } else {
        // Fall back to enabling whatever is connected, unless some physical
        // output is on already. E.g. KWin restored its own layout when a
        // virtual output disappeared, that may have outputs the user keeps off.
        const bool anyEnabled = std::ranges::any_of(outputs, [this](const auto &output) {
            return isHardware(output) && !isExternal(output) && output->isConnected() && output->isEnabled();
        });
        for (const auto &output : outputs) {
            if (!isHardware(output) || isExternal(output) || !output->isConnected() || (anyEnabled && !output->isEnabled())) {
                continue;
            }
            if (!output->isEnabled()) {
                qCInfo(KRDP_DISPLAYS) << "Enabling physical output" << output->name();
                output->setEnabled(true);
                changed = true;
            }

            savedPriorities.append({int(output->priority()), output});

            physicalGeometry |= QRect(output->pos(), config->logicalSizeForOutputInt(*output));
        }
    }

    std::ranges::stable_sort(savedPriorities, {}, &std::pair<int, KScreen::OutputPtr>::first);
    QMap<KScreen::OutputPtr, uint32_t> priorities;
    for (const auto &[savedPriority, output] : std::as_const(savedPriorities)) {
        priorities.insert(output, priorities.size() + 1);
    }

    // Remote sessions that are still going continue on their virtual
    // monitors, placed to the right of the physical ones.
    placeVirtualOutputs(config, physicalGeometry.isValid() ? physicalGeometry.right() + 1 : 0, priorities, changed);
    applyPriorities(config, priorities, changed);

    return changed;
}

void VirtualDisplayManager::applyPriorities(const KScreen::ConfigPtr &config, QMap<KScreen::OutputPtr, uint32_t> &priorities, bool &changed)
{
    // Enabled outputs we do not place, e.g. the virtual monitors of sessions
    // that are being released, go last. Otherwise libkscreen fits them in
    // between the others and those do not get the priorities we want.
    QList<KScreen::OutputPtr> others;
    for (const auto &output : config->outputs()) {
        if (output->isEnabled() && !priorities.contains(output)) {
            others.append(output);
        }
    }
    std::ranges::stable_sort(others, {}, &KScreen::Output::priority);
    for (const auto &output : std::as_const(others)) {
        priorities.insert(output, priorities.size() + 1);
    }

    const bool differs = std::ranges::any_of(priorities.asKeyValueRange(), [](const auto &entry) {
        return entry.first->priority() != entry.second;
    });
    if (differs) {
        config->setOutputPriorities(priorities);
        changed = true;
    }
}

bool VirtualDisplayManager::applyExtended(const KScreen::ConfigPtr &config)
{
    // Place our outputs to the right of everything else that is enabled.
    int x = 0;
    QList<KScreen::OutputPtr> others;
    for (const auto &output : config->outputs()) {
        if (isOurs(output) || !output->isConnected() || !output->isEnabled()) {
            continue;
        }
        x = std::max(x, output->pos().x() + config->logicalSizeForOutputInt(*output).width());
        others.append(output);
    }

    std::ranges::stable_sort(others, {}, &KScreen::Output::priority);
    QMap<KScreen::OutputPtr, uint32_t> priorities;
    for (const auto &output : std::as_const(others)) {
        priorities.insert(output, priorities.size() + 1);
    }

    bool changed = false;
    const int otherCount = priorities.size();
    placeVirtualOutputs(config, x, priorities, changed);
    // Only touch priorities once we have something to place.
    if (priorities.size() > otherCount) {
        applyPriorities(config, priorities, changed);
    }
    return changed;
}

void VirtualDisplayManager::placeVirtualOutputs(const KScreen::ConfigPtr &config, int x, QMap<KScreen::OutputPtr, uint32_t> &priorities, bool &changed)
{
    // The monitors of one client are placed like they are on the client,
    // clients are placed next to each other.
    QList<const void *> groups;
    for (const auto &display : m_displays) {
        if (!groups.contains(display->group)) {
            groups.append(display->group);
        }
    }

    for (const void *group : std::as_const(groups)) {
        int groupWidth = 0;
        for (const auto &display : m_displays) {
            auto output = display->group == group && display->outputId != -1 ? config->output(display->outputId) : KScreen::OutputPtr();
            if (!output) {
                continue;
            }

            if (!output->isEnabled()) {
                output->setEnabled(true);
                changed = true;
            }
            const QPoint pos = QPoint(x, 0) + display->position;
            if (output->pos() != pos) {
                output->setPos(pos);
                changed = true;
            }
            priorities.insert(output, priorities.size() + 1);

            groupWidth = std::max(groupWidth, display->position.x() + config->logicalSizeForOutputInt(*output).width());
        }
        x += groupWidth;
    }

    // External outputs go after ours, they only get enabled and placed.
    for (const auto &output : config->outputs()) {
        if (!output->isConnected() || !isExternal(output)) {
            continue;
        }
        if (!output->isEnabled()) {
            output->setEnabled(true);
            changed = true;
        }
        const QPoint pos(x, 0);
        if (output->pos() != pos) {
            output->setPos(pos);
            changed = true;
        }
        priorities.insert(output, priorities.size() + 1);
        x += config->logicalSizeForOutputInt(*output).width();
    }
}

bool VirtualDisplayManager::applyDisplayModes(const KScreen::ConfigPtr &config)
{
    bool changed = false;

    for (const auto &display : m_displays) {
        auto output = display->outputId != -1 ? config->output(display->outputId) : KScreen::OutputPtr();
        if (!output) {
            continue;
        }

        if (auto mode = findMode(output, display->size, RefreshRate)) {
            if (output->currentModeId() != mode->id()) {
                output->setCurrentModeId(mode->id());
                changed = true;
            }
        } else {
            // KWin lets us add arbitrary modes to virtual outputs. Once the
            // mode shows up in the output's mode list it gets selected above.
            const QList<KScreen::ModeInfo> customModes{KScreen::ModeInfo{
                .size = display->size,
                .refreshRate = RefreshRate,
                .flags = KScreen::ModeInfo::Flag::Custom,
            }};
            if (output->customModes() != customModes) {
                output->setCustomModes(customModes);
                changed = true;
            }
        }

        if (!sameScale(output->scale(), display->scale)) {
            output->setScale(display->scale);
            changed = true;
        }

        if (display->session) {
            display->session->setVirtualMonitorScale(display->scale);
        }
    }

    return changed;
}

void VirtualDisplayManager::apply(const KScreen::ConfigPtr &config)
{
    if (!KScreen::Config::canBeApplied(config)) {
        qCWarning(KRDP_DISPLAYS) << "Refusing to apply an invalid output configuration";
        releaseSessions();
        return;
    }

    m_operationInFlight = true;
    m_lastApply.start();

    auto operation = new KScreen::SetConfigOperation(config);
    connect(operation, &KScreen::ConfigOperation::finished, this, [this](KScreen::ConfigOperation *operation) {
        m_operationInFlight = false;
        m_lastApply.start();
        if (operation->hasError()) {
            qCWarning(KRDP_DISPLAYS) << "Applying the output configuration failed:" << operation->errorString();
        }
        // The config monitor updates m_config shortly after, check again
        // once that happened.
        scheduleReconcile(ApplySettleMs);
    });
}

void VirtualDisplayManager::releaseSessions()
{
    m_releaseTimer.stop();
    m_releasedSessions.clear();
}

void VirtualDisplayManager::setExclusive(bool exclusive)
{
    if (m_exclusive == exclusive) {
        return;
    }

    m_exclusive = exclusive;
    qCInfo(KRDP_DISPLAYS) << (exclusive ? "Physical outputs disabled, remote session is exclusive" : "Physical outputs are active");
    Q_EMIT exclusiveChanged(exclusive);
}

QJsonArray VirtualDisplayManager::physicalLayout(const KScreen::ConfigPtr &config) const
{
    QJsonArray outputs;

    for (const auto &output : config->outputs()) {
        // Only the physical outputs get restored. A virtual output of another
        // program would make a layout without any physical output look usable.
        if (isOurs(output) || !isHardware(output) || !output->isConnected()) {
            continue;
        }

        const auto mode = output->currentMode();
        outputs.append(QJsonObject{
            {u"name"_s, output->name()},
            {u"hash"_s, output->hashMd5()},
            {u"enabled"_s, output->isEnabled()},
            {u"x"_s, output->pos().x()},
            {u"y"_s, output->pos().y()},
            {u"width"_s, mode ? mode->size().width() : 0},
            {u"height"_s, mode ? mode->size().height() : 0},
            {u"refreshRate"_s, mode ? mode->refreshRate() : 0.0},
            {u"scale"_s, output->scale()},
            {u"priority"_s, int(output->priority())},
        });
    }

    return outputs;
}

void VirtualDisplayManager::saveLayout(const KScreen::ConfigPtr &config)
{
    auto outputs = physicalLayout(config);

    m_physicalOutputsAtEntry.clear();
    bool anyEnabled = false;
    for (const auto &value : std::as_const(outputs)) {
        m_physicalOutputsAtEntry.append(value.toObject()[u"name"_s].toString());
        anyEnabled = anyEnabled || value.toObject()[u"enabled"_s].toBool();
    }
    if (!anyEnabled && !m_localLayout.isEmpty()) {
        // KWin turned them off already, when it created an external output
        // with the configuration it stored during an earlier remote session.
        qCInfo(KRDP_DISPLAYS) << "Physical outputs are off already, saving their last local layout";
        outputs = m_localLayout;
    }

    auto group = layoutGroup();
    group.writeEntry("Outputs", QJsonDocument(outputs).toJson(QJsonDocument::Compact));
    group.sync();
    m_haveSavedLayout = true;

    qCInfo(KRDP_DISPLAYS) << "Saved layout of physical outputs" << m_physicalOutputsAtEntry;
}

void VirtualDisplayManager::clearSavedLayout()
{
    auto group = layoutGroup();
    group.deleteGroup();
    group.sync();
    m_haveSavedLayout = false;
    m_physicalOutputsAtEntry.clear();
}

bool VirtualDisplayManager::isOurs(const KScreen::OutputPtr &output) const
{
    const bool managed = std::ranges::any_of(m_displays, [&output](const auto &display) {
        return display->outputId == output->id();
    });
    // Also catches outputs of sessions that are being released.
    return managed || output->name().startsWith(VirtualOutputPrefix + MonitorNameBase) || isExternal(output);
}

bool VirtualDisplayManager::isExternal(const KScreen::OutputPtr &output) const
{
    return m_externalOutputs.contains(output->name());
}

bool VirtualDisplayManager::isHardware(const KScreen::OutputPtr &output)
{
    return !output->name().startsWith(VirtualOutputPrefix);
}

#include "moc_VirtualDisplayManager.cpp"
