// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#include "watchparty.hpp"
#include "player/player_controller.hpp"
#include <vlc_player.h>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QApplication>
#include <algorithm>
#include <cmath>

WatchPartyDialog::WatchPartyDialog(qt_intf_t *intf) : QVLCDialog(nullptr, intf)
{
    setWindowTitle(qtr("Watch Party"));
    resize(540, 640);
    auto *layout = new QVBoxLayout(this);
    auto *help = new QLabel(qtr("Open the same offline video in VLC on each computer, then verify it. The host controls playback using VLC's normal controls."), this);
    help->setWordWrap(true); layout->addWidget(help);
    verifyButton = new QPushButton(qtr("Verify current video"), this); layout->addWidget(verifyButton);
    layout->addWidget(new QLabel(qtr("Shared relay URL (HTTPS for internet parties)"), this));
    relayEdit = new QLineEdit(QStringLiteral("http://127.0.0.1:8787"), this); layout->addWidget(relayEdit);
    codeEdit = new QLineEdit(this); codeEdit->setPlaceholderText(qtr("8-character party code")); codeEdit->setMaxLength(8); layout->addWidget(codeEdit);
    auto *buttons = new QHBoxLayout;
    createButton = new QPushButton(qtr("Create"), this); joinButton = new QPushButton(qtr("Join"), this); leaveButton = new QPushButton(qtr("Leave"), this);
    buttons->addWidget(createButton); buttons->addWidget(joinButton); buttons->addWidget(leaveButton); layout->addLayout(buttons);
    room = new QLabel(this); layout->addWidget(room);
    status = new QLabel(qtr("No video verified."), this); status->setWordWrap(true); layout->addWidget(status);
    chat = new QPlainTextEdit(this); chat->setReadOnly(true); chat->setMaximumBlockCount(400); layout->addWidget(chat);
    messageEdit = new QLineEdit(this); messageEdit->setMaxLength(1000); messageEdit->setPlaceholderText(qtr("Message the party")); layout->addWidget(messageEdit);
    sendButton = new QPushButton(qtr("Send"), this); layout->addWidget(sendButton);
    connect(verifyButton, &QPushButton::clicked, this, &WatchPartyDialog::verify);
    connect(createButton, &QPushButton::clicked, this, [this] { join(true); });
    connect(joinButton, &QPushButton::clicked, this, [this] { join(false); });
    connect(leaveButton, &QPushButton::clicked, this, &WatchPartyDialog::leave);
    connect(sendButton, &QPushButton::clicked, this, &WatchPartyDialog::send);
    connect(messageEdit, &QLineEdit::returnPressed, this, &WatchPartyDialog::send);
    timer.setInterval(300); connect(&timer, &QTimer::timeout, this, &WatchPartyDialog::sync); timer.start();
    updateButtons();
}
WatchPartyDialog::~WatchPartyDialog() { leave(); }
void WatchPartyDialog::pause()
{
    vlc_player_locker lock(p_intf->p_player);
    vlc_player_Pause(p_intf->p_player);
}
bool WatchPartyDialog::unchanged() const
{
    QFileInfo info(path);
    return !digest.isEmpty() && THEMIM->getUrl().toLocalFile() == path && info.isFile() && info.size() == size && info.lastModified() == modified
        && std::abs(THEMIM->getLength().toVLCTick() / double(CLOCK_FREQ) - duration) <= 1.;
}
void WatchPartyDialog::updateButtons()
{
    const bool joined = !token.isEmpty();
    verifyButton->setEnabled(!joined && !busy && !hashing);
    createButton->setEnabled(!joined && !busy && !hashing && !digest.isEmpty());
    joinButton->setEnabled(createButton->isEnabled());
    leaveButton->setEnabled(joined && !busy);
    sendButton->setEnabled(joined && !sending);
    messageEdit->setEnabled(joined); relayEdit->setEnabled(!joined && !busy); codeEdit->setReadOnly(joined);
}
void WatchPartyDialog::verify()
{
    path = THEMIM->getUrl().toLocalFile(); digest.clear();
    QFileInfo info(path);
    if (!info.isFile() || info.size() <= 0 || !THEMIM->isSeekable() || THEMIM->getLength().toVLCTick() <= 0) {
        status->setText(qtr("Open a seekable local video in VLC first.")); updateButtons(); return;
    }
    pause(); size = info.size(); modified = info.lastModified(); duration = THEMIM->getLength().toVLCTick() / double(CLOCK_FREQ);
    file.setFileName(path);
    if (!file.open(QIODevice::ReadOnly)) { status->setText(file.errorString()); updateButtons(); return; }
    hash.reset(); hashing = true; updateButtons(); status->setText(qtr("Verifying the entire video…")); hashChunk();
}
void WatchPartyDialog::hashChunk()
{
    // Bounded chunks keep the UI responsive without sharing a player across threads.
    const auto chunk = file.read(1024 * 1024);
    if (file.error() != QFileDevice::NoError) {
        status->setText(file.errorString()); file.close(); hashing = false; updateButtons(); return;
    }
    hash.addData(chunk);
    if (!file.atEnd()) { QTimer::singleShot(0, this, &WatchPartyDialog::hashChunk); return; }
    file.close(); hashing = false; digest = QString::fromLatin1(hash.result().toHex());
    if (!unchanged()) { digest.clear(); status->setText(qtr("Video changed during verification. Try again.")); }
    else status->setText(qtr("Verified: %1").arg(QFileInfo(path).fileName()));
    updateButtons();
}
void WatchPartyDialog::post(const QString &suffix, const QJsonObject &body, std::function<void(QJsonObject)> done, bool playback)
{
    QNetworkRequest request{QUrl(relay + suffix)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(3500);
    if (!token.isEmpty()) request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + token.toUtf8());
    const auto start = QDateTime::currentMSecsSinceEpoch(); const int session = generation;
    auto *reply = network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, done, playback, start, session] {
        reply->deleteLater();
        if (session != generation) return;
        if (playback) busy = false;
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() != QNetworkReply::NoError || result.isEmpty()) {
            if (playback) pause();
            status->setText(result.value(QStringLiteral("error")).toString(reply->errorString()));
            if (playback) {
                const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (http == 401 || http == 404) { token.clear(); code.clear(); ++generation; }
            }
            sending = false; updateButtons(); return;
        }
        const auto end = QDateTime::currentMSecsSinceEpoch();
        if (result.contains(QStringLiteral("serverTime")) && end - start < minRtt) {
            minRtt = end - start; offset = result.value(QStringLiteral("serverTime")).toDouble() - (start + end) / 2.;
        }
        done(result); updateButtons();
    });
}
void WatchPartyDialog::join(bool creating)
{
    if (busy || hashing || !token.isEmpty()) return;
    if (!unchanged()) { status->setText(qtr("Verify the current video first.")); return; }
    const QUrl url(relayEdit->text().trimmed());
    const bool local = url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("localhost") || url.host() == QStringLiteral("::1");
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() || (url.scheme() != QStringLiteral("https") && !(local && url.scheme() == QStringLiteral("http")))) {
        status->setText(qtr("Enter an HTTPS relay URL (HTTP is allowed for localhost).")); return;
    }
    const auto enteredCode = codeEdit->text().trimmed().toUpper();
    if (!creating && !QRegularExpression(QStringLiteral("^[A-Z2-9]{8}$")).match(enteredCode).hasMatch()) { status->setText(qtr("Enter an 8-character party code.")); return; }
    relay = url.toString(QUrl::StripTrailingSlash); offset = 0; minRtt = 1e100; pause(); busy = true; updateButtons();
    QJsonObject media{{QStringLiteral("hash"), digest}, {QStringLiteral("size"), double(size)}, {QStringLiteral("duration"), duration}};
    post(creating ? QStringLiteral("/rooms") : QStringLiteral("/rooms/%1/join").arg(enteredCode), {{QStringLiteral("media"), media}}, [this, creating](QJsonObject result) {
        token = result.value(QStringLiteral("token")).toString(); code = result.value(QStringLiteral("code")).toString(); host = creating;
        cursor = 0; chat->clear(); codeEdit->setText(code); room->setText(qtr("Party: %1").arg(code));
    }, true);
}
void WatchPartyDialog::appendMessages(const QJsonArray &messages)
{
    for (const auto &entry : messages) {
        const auto m = entry.toObject();
        chat->appendPlainText(m.value(QStringLiteral("label")).toString() + QStringLiteral(": ") + m.value(QStringLiteral("text")).toString());
    }
}
void WatchPartyDialog::sync()
{
    if (busy || token.isEmpty()) return;
    const bool valid = unchanged() && (THEMIM->getPlayingState() == PlayerController::PLAYING_STATE_PLAYING || THEMIM->getPlayingState() == PlayerController::PLAYING_STATE_PAUSED);
    QJsonObject state{{QStringLiteral("position"), THEMIM->getTime().toVLCTick() / double(CLOCK_FREQ)}, {QStringLiteral("playing"), THEMIM->getPlayingState() == PlayerController::PLAYING_STATE_PLAYING}, {QStringLiteral("at"), QDateTime::currentMSecsSinceEpoch() + offset}};
    busy = true;
    post(QStringLiteral("/rooms/%1/sync").arg(code), {{QStringLiteral("ready"), valid}, {QStringLiteral("state"), state}, {QStringLiteral("chatCursor"), cursor}}, [this, valid](QJsonObject r) {
        appendMessages(r.value(QStringLiteral("messages")).toArray()); cursor = r.value(QStringLiteral("chatCursor")).toInt(cursor);
        if (!valid || !r.value(QStringLiteral("ready")).toBool() || (host && r.value(QStringLiteral("forcedPause")).toBool())) { pause(); THEMIM->setRate(1.f); status->setText(qtr("Paused: waiting for all participants and the verified video.")); return; }
        status->setText(qtr("%1 participant(s). %2").arg(r.value(QStringLiteral("members")).toInt()).arg(host ? qtr("You control playback.") : qtr("Following host.")));
        if (host) { THEMIM->setRate(1.f); return; }
        const auto s = r.value(QStringLiteral("state")).toObject(); const bool playing = s.value(QStringLiteral("playing")).toBool();
        const double target = std::clamp(s.value(QStringLiteral("position")).toDouble() + (playing ? std::max(0., QDateTime::currentMSecsSinceEpoch() + offset - s.value(QStringLiteral("at")).toDouble()) / 1000. : 0.), 0., duration);
        const double drift = target - THEMIM->getTime().toVLCTick() / double(CLOCK_FREQ);
        if (std::abs(drift) > .8 || (!playing && std::abs(drift) > .15)) { THEMIM->setTime(vlc_tick_t(target * CLOCK_FREQ)); THEMIM->setRate(1.f); }
        else THEMIM->setRate(playing && std::abs(drift) > .1 ? float(1 + std::clamp(drift * .05, -.04, .04)) : 1.f);
        vlc_player_locker lock(p_intf->p_player);
        if (playing) vlc_player_Resume(p_intf->p_player); else vlc_player_Pause(p_intf->p_player);
    }, true);
}
void WatchPartyDialog::send()
{
    if (token.isEmpty() || sending || messageEdit->text().trimmed().isEmpty()) return;
    sending = true; updateButtons(); const auto text = messageEdit->text();
    post(QStringLiteral("/rooms/%1/chat").arg(code), {{QStringLiteral("text"), text}}, [this, text](QJsonObject) {
        sending = false; if (messageEdit->text() == text) messageEdit->clear();
        // The sync cursor delivers our own message exactly once, in room order.
    });
}
void WatchPartyDialog::leave()
{
    if (!token.isEmpty()) {
        pause(); THEMIM->setRate(1.f);
        // Owned by the application so a close of this dialog cannot cancel the leave.
        auto *manager = new QNetworkAccessManager(qApp);
        QNetworkRequest request{QUrl(relay + QStringLiteral("/rooms/%1/leave").arg(code))};
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + token.toUtf8()); request.setTransferTimeout(3500);
        auto *reply = manager->post(request, QByteArrayLiteral("{}"));
        connect(reply, &QNetworkReply::finished, manager, &QObject::deleteLater);
    }
    ++generation; token.clear(); code.clear(); cursor = 0; busy = sending = false; chat->clear(); room->clear(); updateButtons();
}
