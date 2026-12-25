#pragma once

#include "common/websockets/WebSocketPool.hpp"

#include <pajlada/signals/signal.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>

#include <memory>
#include <optional>

namespace chatterino {

struct AdWarning {
    enum class State {
        Upcoming,
        Snoozed,
        Running,
    };

    State state = State::Upcoming;
    QDateTime receivedAt;
    /// When the ad starts, or when it ends if it's running. Invalid if a
    /// snoozed ad doesn't have a new time yet.
    QDateTime countdownTo;
    int lengthSeconds = 0;
    std::optional<int> snoozesLeft;
};

struct AdWarningText {
    QString title;
    QString details;
    /// Share of the countdown that's left, from 0 to 1
    double fractionLeft = 0;
};

/// Returns nullopt once the warning is over.
std::optional<AdWarningText> describeAdWarning(const AdWarning &warning,
                                               const QDateTime &now);

/// Turns the ad messages broadcast by the streamer.bot actions into the
/// current ad warning.
class AdWarningTracker
{
public:
    /// Returns true if the message changed the current warning.
    bool handleMessage(const QJsonObject &message, const QDateTime &now);

    const std::optional<AdWarning> &current() const;

private:
    bool noteSnoozes(const QJsonObject &payload, const QString &countKey,
                     const QDateTime &now);

    std::optional<AdWarning> current_;
    /// A drop in this count means an ad was snoozed. Twitch has no event for it.
    std::optional<int> lastSnoozes_;
};

/// Receives ad warnings from streamer.bot's WebSocket server.
class StreamerbotAds : public QObject
{
public:
    static StreamerbotAds &instance();

    void init();
    void stop();

    const std::optional<AdWarning> &warning() const;

    pajlada::Signals::NoArgSignal warningChanged;

private:
    StreamerbotAds();

    void applySettings();
    void connectSocket();
    void disconnectSocket();
    void handleClosed(int generation);
    void handleMessage(int generation, const QByteArray &data);
    void send(const QJsonObject &message);
    void subscribe();

    AdWarningTracker tracker_;

    std::unique_ptr<WebSocketPool> pool_;
    WebSocketHandle socket_;
    /// Used to ignore events from sockets we already closed
    int generation_ = 0;
    QTimer connectTimer_;
    QTimer scheduleTimer_;
    pajlada::Signals::SignalHolder signalHolder_;

    friend class StreamerbotListener;
};

}  // namespace chatterino
