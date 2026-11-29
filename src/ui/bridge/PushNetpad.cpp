// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 DosukaSOL and the PushFPS contributors. Part of PushFPS, a modified version of Veyra.
// WASDsense: "Control the PS5 over the network". While a local picture plays (the capture card, or any
// source that is not a PS5, Xbox or PC stream), the controller and the keyboard and mouse go straight to
// the WASDsense payload on the PS5 as UDP datagrams, which makes them a virtual DualSense there. No
// Remote Play session: every changed state leaves the moment it is read (remoteplay/PushNetpad.h).
#include "../QmlPlayerBridge_p.h"

#include <format>
#include <random>

#include "veyra/Log.h"

namespace veyra::ui {

namespace netpad = remoteplay::netpad;

namespace {
// Read every 2 ms: the pad's own changes go at once; the keyboard and mouse do not wait for this at all
// (they are sent from their input events, kbmSend).
constexpr int kPollMs = 2;
} // namespace

QVariantMap QmlPlayerBridge::pushNetpad() const {
    const auto& i = *impl_;
    QVariantMap out = i.netpadState;
#ifdef VEYRA_ENABLE_REMOTEPLAY
    out[QStringLiteral("available")] = true;
#else
    out[QStringLiteral("available")] = false;
#endif
    out[QStringLiteral("enabled")] = i.prefBool("ps5Netpad", false);
    out[QStringLiteral("background")] = i.prefBool("ps5NetpadBackground", false);
    out[QStringLiteral("host")] = i.prefString("ps5NetpadHost");
    out[QStringLiteral("port")] = i.prefInt("ps5NetpadPort", netpad::kDefaultPort);
    out[QStringLiteral("key")] = i.prefString("ps5NetpadKey");
    if (!out.contains(QStringLiteral("state"))) out[QStringLiteral("state")] = QStringLiteral("off");
    return out;
}

void QmlPlayerBridge::pushNetpadSet(const QString& key, const QVariant& value) {
    auto& i = *impl_;
    static const QHash<QString, QString> keys{{QStringLiteral("enabled"), QStringLiteral("ps5Netpad")},
                                              {QStringLiteral("background"), QStringLiteral("ps5NetpadBackground")},
                                              {QStringLiteral("host"), QStringLiteral("ps5NetpadHost")},
                                              {QStringLiteral("port"), QStringLiteral("ps5NetpadPort")},
                                              {QStringLiteral("key"), QStringLiteral("ps5NetpadKey")}};
    if (!keys.contains(key)) return;
    QVariant v;
    if (key == QLatin1String("enabled") || key == QLatin1String("background")) v = value.toBool();
    else if (key == QLatin1String("port")) {
        const int port = value.toInt();
        if (port < 1 || port > 65535) { emit notice(tr("端口要在 1 到 65535 之间"), true); emit pushNetpadChanged(); return; }
        v = port;
    } else if (key == QLatin1String("key")) {
        const QString text = value.toString().trimmed();
        if (!netpad::parseKey(text.toStdString())) { emit notice(tr("密钥是最多 32 位的十六进制数（0-9、a-f），也可以留空"), true); emit pushNetpadChanged(); return; }
        v = text;
    } else v = value.toString().trimmed();
    const auto previous = i.prefs;
    i.prefs[keys.value(key)] = v;
    if (!i.savePrefs()) { i.prefs = previous; emit notice(tr("网络控制设置保存失败"), true); emit pushNetpadChanged(); return; }
    veyra::log::info("netpad", std::format("ui {}={}", key.toStdString(), key == QLatin1String("key") ? std::string("…") : v.toString().toStdString()));
    // Where it goes changed (or it was switched off): the next tick opens the link again if it should.
    if (key != QLatin1String("background")) stopNetpad();
    tickNetpad();
}

void QmlPlayerBridge::stopNetpad() {
#ifdef VEYRA_ENABLE_REMOTEPLAY
    auto& i = *impl_;
    if (!i.netpadTimer || !i.netpadTimer->isActive()) return;
    // Let go of everything on the PS5 before going quiet (it would also after 300 ms on its own).
    remoteplay::ControllerState released;
    for (int n = 0; n < 3; ++n) i.netpadOut(released, true);
    i.netpadTimer->stop();
    i.releasePad(Impl::PadNetpad);
    veyra::log::info("netpad", std::format("stop sent={} failed={}", i.netpadSent, i.netpadFailed));
    i.netpadSocket.close();
#endif
}

void QmlPlayerBridge::tickNetpad() {
#ifdef VEYRA_ENABLE_REMOTEPLAY
    auto& i = *impl_;
    const auto& s = i.snapshot;
    const bool enabled = i.prefBool("ps5Netpad", false);
    const QString host = i.prefString("ps5NetpadHost");
    // A local picture: the capture card (or a test pattern, a file) - not a stream that carries its own input.
    const bool localPicture = s.running && !s.failed && !s.remotePlay && !s.moonlightActive
#ifdef VEYRA_ENABLE_XBOX
                              && !s.xboxActive
#endif
        ;
    const bool want = enabled && !host.isEmpty() && localPicture;
    const bool running = i.netpadTimer && i.netpadTimer->isActive();
    if (!want && running) stopNetpad();
    if (want && !running) {
        const int port = i.prefInt("ps5NetpadPort", netpad::kDefaultPort);
        std::string error;
        if (!i.netpadSocket.open(host.toStdString(), std::uint16_t(port), error)) {
            if (i.netpadError != error) {
                i.netpadError = error;
                veyra::log::warn("netpad", std::format("open {}:{} failed: {}", host.toStdString(), port, error));
                emit notice(tr("网络控制 PS5：连不上 %1（%2）").arg(host, QString::fromStdString(error)), true);
            }
        } else {
            i.netpadError.clear();
            i.netpadKey = netpad::parseKey(i.prefString("ps5NetpadKey").toStdString()).value_or(netpad::Key{});
            // A new session each time: the PS5 lets it take over at once after the old one's neutral end.
            i.netpadSession = std::random_device{}();
            i.netpadSeq = 0;
            i.netpadAck.reset();
            i.netpadRtt.clear();
            i.netpadAckAt = std::chrono::steady_clock::now();
            i.netpadAckAskedUs = 0;
            i.netpadPacer.reset();
            i.netpadSent = i.netpadFailed = 0;
            if (!i.acquirePad(Impl::PadNetpad)) veyra::log::warn("netpad", "SDL gamepad initialization failed");
            if (!i.netpadTimer) {
                i.netpadTimer = new QTimer(this);
                i.netpadTimer->setTimerType(Qt::PreciseTimer);
                connect(i.netpadTimer, &QTimer::timeout, this, [this] {
                    auto& j = *impl_;
                    const bool focused = QGuiApplication::focusWindow() != nullptr || j.prefBool("ps5NetpadBackground", false);
                    j.netpadIn();
                    j.netpadOut(j.kbmMix(j.controller.poll(focused), Impl::KbmTarget::Net));
                });
            }
            i.netpadTimer->start(kPollMs);
            veyra::log::info("netpad", std::format("start {} session={:08x} key={}", i.netpadSocket.address(), i.netpadSession,
                                                   (i.netpadKey.k0 | i.netpadKey.k1) ? "set" : "none"));
            emit notice(tr("网络控制 PS5：正在发送到 %1").arg(QString::fromStdString(i.netpadSocket.address())), false);
        }
    }
    QVariantMap next;
    const bool live = i.netpadTimer && i.netpadTimer->isActive();
    // Sending, and the PS5 answers (an ack in the last 1.5 s) or not (payload not running, another key,
    // or this PC not in its allow list).
    const bool answers = live && i.netpadAck && std::chrono::steady_clock::now() - i.netpadAckAt < std::chrono::milliseconds(1500);
    const bool silent = live && !answers && std::chrono::steady_clock::now() - i.netpadAckAt >= std::chrono::milliseconds(1500);
    next[QStringLiteral("state")] = silent ? QStringLiteral("noanswer") : live ? QStringLiteral("sending")
                                  : !enabled ? QStringLiteral("off")
                                  : host.isEmpty() ? QStringLiteral("nohost")
                                  : !i.netpadError.empty() ? QStringLiteral("failed")
                                  : QStringLiteral("waiting");
    next[QStringLiteral("address")] = QString::fromStdString(i.netpadSocket.address());
    next[QStringLiteral("error")] = QString::fromStdString(i.netpadError.empty() ? i.netpadSocket.lastError() : i.netpadError);
    next[QStringLiteral("sent")] = QVariant::fromValue<qulonglong>(i.netpadSent);
    next[QStringLiteral("failed")] = QVariant::fromValue<qulonglong>(i.netpadFailed);
    if (answers) {
        const auto& a = *i.netpadAck;
        next[QStringLiteral("rttMs")] = std::round(i.netpadRtt.median() * 100.0) / 100.0;
        next[QStringLiteral("rttP95Ms")] = std::round(i.netpadRtt.p95() * 100.0) / 100.0;
        next[QStringLiteral("insertUs")] = int(a.recvToInsertUs);
        next[QStringLiteral("padLive")] = (a.state & netpad::kAckLive) != 0;
        next[QStringLiteral("padPending")] = (a.state & netpad::kAckPending) != 0;
        next[QStringLiteral("padInserted")] = (a.state & netpad::kAckInserted) != 0;
        next[QStringLiteral("padEvicted")] = (a.state & netpad::kAckEvicted) != 0;
        next[QStringLiteral("padHid")] = (a.state & netpad::kAckHid) != 0;
        next[QStringLiteral("title")] = QString::fromStdString(a.title);
        next[QStringLiteral("insertResult")] = QStringLiteral("0x%1").arg(quint32(a.insertResult), 8, 16, QLatin1Char('0'));
    }
    const auto pad = i.controller.capabilities();
    next[QStringLiteral("pad")] = live && pad.connected ? QString::fromStdString(pad.name) : QString();
    if (next != i.netpadState) {
        // The counters change all the time: the interface hears of them about once a second.
        bool onlyCounters = true;
        for (const char* k : {"state", "error", "pad", "padLive", "padPending", "padEvicted", "padHid", "title"})
            onlyCounters = onlyCounters && next.value(QString::fromLatin1(k)) == i.netpadState.value(QString::fromLatin1(k));
        const QString was = i.netpadState.value(QStringLiteral("state")).toString();
        const QString is = next.value(QStringLiteral("state")).toString();
        if (is != was && is == QLatin1String("noanswer")) {
            veyra::log::warn("netpad", std::format("no ack from {}", i.netpadSocket.address()));
            emit notice(tr("网络控制 PS5：PS5 没有回应。WASDsense 载荷在运行吗？密钥一致吗？这台电脑在 allow 列表里吗？"), true);
        }
        if (is != was && is == QLatin1String("sending") && was == QLatin1String("noanswer"))
            veyra::log::info("netpad", "the PS5 answers");
        const auto now = std::chrono::steady_clock::now();
        static thread_local std::chrono::steady_clock::time_point told{};
        if (!onlyCounters || now - told >= std::chrono::seconds(1)) {
            told = now;
            i.netpadState = next;
            emit pushNetpadChanged();
        }
    }
#endif
}

} // namespace veyra::ui
