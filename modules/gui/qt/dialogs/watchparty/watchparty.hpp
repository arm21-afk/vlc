// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef VLC_QT_WATCHPARTY_HPP
#define VLC_QT_WATCHPARTY_HPP
#include "widgets/native/qvlcframe.hpp"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QTimer>
#include <functional>
class QLineEdit;
class QLabel;
class QPushButton;
class QPlainTextEdit;
class WatchPartyDialog : public QVLCDialog
{
    Q_OBJECT
public:
    explicit WatchPartyDialog(qt_intf_t *);
    ~WatchPartyDialog() override;
private:
    void verify();
    void hashChunk();
    void join(bool host);
    void sync();
    void leave();
    void send();
    void pause();
    bool unchanged() const;
    void updateButtons();
    void appendMessages(const QJsonArray &);
    void post(const QString &, const QJsonObject &, std::function<void(QJsonObject)>, bool playback = false);
    QLineEdit *relayEdit, *codeEdit, *messageEdit;
    QLabel *status, *room;
    QPushButton *verifyButton, *createButton, *joinButton, *leaveButton, *sendButton;
    QPlainTextEdit *chat;
    QNetworkAccessManager network;
    QTimer timer;
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QString path, digest, relay, code, token;
    qint64 size = 0;
    QDateTime modified;
    double duration = 0, offset = 0, minRtt = 1e100;
    int cursor = 0, generation = 0;
    bool host = false, hashing = false, busy = false, sending = false;
};
#endif
