#include "providers/moltorino/StreamerbotAds.hpp"

#include "singletons/Settings.hpp"
#include "util/PostToThread.hpp"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QPointer>
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <chrono>

namespace chatterino {

Q_LOGGING_CATEGORY(chatterinoStreamerbot, "chatterino.moltorino.streamerbot",
                   QtWarningMsg)

namespace {

using namespace std::chrono_literals;

constexpr auto RECONNECT_DELAY = 3s;
/// Settings are applied on every keystroke, so wait until typing stops.
constexpr auto SETTINGS_DELAY = 500ms;
constexpr auto SCHEDULE_INTERVAL = 30s;
constexpr qint64 SNOOZE_WAIT_MS = 60'000;

const QString SCHEDULE_ACTION = QStringLiteral("Feed: ad schedule");

/// The actions send UTC times, but not always with a time zone.
QDateTime parseUtc(const QJsonValue &value)
{
    auto time = QDateTime::fromString(value.toString().replace(' ', 'T'),
                                      Qt::ISODateWithMs);
    if (time.timeSpec() == Qt::LocalTime)
    {
        time.setTimeSpec(Qt::UTC);
    }
    return time;
}

QString formatCountdown(qint64 ms)
{
    const auto seconds = (std::max<qint64>(ms, 0) + 500) / 1000;
    return QStringLiteral("%1:%2")
        .arg(seconds / 60)
        .arg(seconds % 60, 2, 10, QChar('0'));
}

/// WebsocketBroadcastJson sends the action's JSON as is or wrapped in a
/// General.Custom event, depending on the streamer.bot version.
QJsonObject unwrapPayload(const QJsonObject &message)
{
    if (message["event"].toObject()["source"].toString() != "General")
    {
        return message;
    }

    auto payload = message["data"];
    if (const auto inner = payload.toObject()["data"];
        !inner.isUndefined() && !inner.isNull())
    {
        payload = inner;
    }
    if (payload.isString())
    {
        return QJsonDocument::fromJson(payload.toString().toUtf8()).object();
    }
    return payload.toObject();
}

QString sha256Base64(const QString &text)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256)
            .toBase64());
}

}  // namespace

std::optional<AdWarningText> describeAdWarning(const AdWarning &warning,
                                               const QDateTime &now)
{
    const auto msLeft =
        warning.countdownTo.isValid() ? now.msecsTo(warning.countdownTo) : 0;
    const auto countdown = formatCountdown(msLeft);

    AdWarningText text;
    QStringList details{QStringLiteral("Ads")};

    if (warning.state == AdWarning::State::Snoozed)
    {
        if (msLeft > 0)
        {
            text.title = QStringLiteral(u"Ad snoozed \u00b7 next ad in %1")
                             .arg(countdown);
        }
        else if (warning.receivedAt.msecsTo(now) < SNOOZE_WAIT_MS)
        {
            text.title = QStringLiteral(
                u"Ad snoozed \u00b7 waiting for the new ad time");
        }
        else
        {
            return std::nullopt;
        }
    }
    else
    {
        if (msLeft <= 0)
        {
            return std::nullopt;
        }
        if (warning.state == AdWarning::State::Running)
        {
            text.title = QStringLiteral(u"Ad break running \u00b7 %1 left")
                             .arg(countdown);
        }
        else
        {
            text.title = QStringLiteral("Ad break in %1").arg(countdown);
            if (warning.lengthSeconds > 0)
            {
                details.append(
                    QStringLiteral("%1s long").arg(warning.lengthSeconds));
            }
        }
        const auto total = warning.receivedAt.msecsTo(warning.countdownTo);
        text.fractionLeft = double(msLeft) / double(std::max(total, msLeft));
    }

    if (warning.snoozesLeft)
    {
        details.append(
            *warning.snoozesLeft == 1
                ? QStringLiteral("1 snooze left")
                : QStringLiteral("%1 snoozes left").arg(*warning.snoozesLeft));
    }
    text.details = details.join(QStringLiteral(u" \u00b7 "));
    return text;
}

bool AdWarningTracker::handleMessage(const QJsonObject &message,
                                     const QDateTime &now)
{
    const auto payload = unwrapPayload(message);
    const auto type = payload["sbfeed"].toString();

    if (type == "UpcomingAd")
    {
        this->noteSnoozes(payload, "snoozesLeft", now);

        AdWarning warning{
            .state = AdWarning::State::Upcoming,
            .receivedAt = now,
            .countdownTo = parseUtc(payload["nextAdAt"]),
            .lengthSeconds = payload["adLength"].toVariant().toInt(),
            .snoozesLeft = this->lastSnoozes_,
        };
        if (!warning.countdownTo.isValid())
        {
            warning.countdownTo =
                now.addSecs(payload["minutes"].toVariant().toInt() * 60);
        }
        this->current_ = warning;
        return true;
    }

    if (type == "AdRun")
    {
        const auto length = payload["adLength"].toVariant().toInt();
        this->current_ = AdWarning{
            .state = AdWarning::State::Running,
            .receivedAt = now,
            .countdownTo = now.addSecs(length),
            .lengthSeconds = length,
            .snoozesLeft = std::nullopt,
        };
        return true;
    }

    if (type == "AdSchedule")
    {
        return this->noteSnoozes(payload, "snoozeCount", now);
    }

    return false;
}

bool AdWarningTracker::noteSnoozes(const QJsonObject &payload,
                                   const QString &countKey,
                                   const QDateTime &now)
{
    if (!payload[countKey].isDouble())
    {
        return false;
    }

    const int count = payload[countKey].toInt();
    const bool snoozed = this->lastSnoozes_ && count < *this->lastSnoozes_;
    this->lastSnoozes_ = count;
    if (snoozed)
    {
        this->current_ = AdWarning{
            .state = AdWarning::State::Snoozed,
            .receivedAt = now,
            .countdownTo = parseUtc(payload["nextAdAt"]),
            .lengthSeconds = 0,
            .snoozesLeft = count,
        };
    }
    return snoozed;
}

const std::optional<AdWarning> &AdWarningTracker::current() const
{
    return this->current_;
}

class StreamerbotListener : public WebSocketListener
{
public:
    StreamerbotListener(StreamerbotAds *ads, int generation)
        : ads_(ads)
        , generation_(generation)
    {
    }

    void onOpen() override
    {
        // streamer.bot speaks first
    }

    void onTextMessage(QByteArray data) override
    {
        runInGuiThread([ads = this->ads_, generation = this->generation_,
                        data = std::move(data)] {
            if (ads)
            {
                ads->handleMessage(generation, data);
            }
        });
    }

    void onBinaryMessage(QByteArray /*data*/) override
    {
    }

    void onClose(std::unique_ptr<WebSocketListener> /*self*/) override
    {
        runInGuiThread([ads = this->ads_, generation = this->generation_] {
            if (ads)
            {
                ads->handleClosed(generation);
            }
        });
    }

private:
    QPointer<StreamerbotAds> ads_;
    int generation_;
};

StreamerbotAds::StreamerbotAds()
{
    this->connectTimer_.setSingleShot(true);
    QObject::connect(&this->connectTimer_, &QTimer::timeout, this, [this] {
        this->connectSocket();
    });

    this->scheduleTimer_.setInterval(SCHEDULE_INTERVAL);
    QObject::connect(&this->scheduleTimer_, &QTimer::timeout, this, [this] {
        this->send({
            {"request", "DoAction"},
            {"action", QJsonObject{{"name", SCHEDULE_ACTION}}},
            {"id", "ad-schedule"},
        });
    });
}

StreamerbotAds &StreamerbotAds::instance()
{
    static StreamerbotAds ads;
    return ads;
}

void StreamerbotAds::init()
{
    auto *settings = getSettings();
    settings->showStreamerbotAdBanner.connect(
        [this](bool) {
            this->applySettings();
        },
        this->signalHolder_, false);
    settings->streamerbotUrl.connect(
        [this](const QString &) {
            this->applySettings();
        },
        this->signalHolder_, false);
    settings->streamerbotPassword.connect(
        [this](const QString &) {
            this->applySettings();
        },
        this->signalHolder_, false);
    this->applySettings();
}

void StreamerbotAds::stop()
{
    this->signalHolder_.clear();
    this->connectTimer_.stop();
    this->disconnectSocket();
    this->pool_.reset();
}

const std::optional<AdWarning> &StreamerbotAds::warning() const
{
    return this->tracker_.current();
}

void StreamerbotAds::applySettings()
{
    this->disconnectSocket();
    if (getSettings()->showStreamerbotAdBanner)
    {
        this->connectTimer_.start(SETTINGS_DELAY);
        return;
    }

    this->connectTimer_.stop();
    this->tracker_ = {};
    this->warningChanged.invoke();
}

void StreamerbotAds::connectSocket()
{
    const QUrl url(getSettings()->streamerbotUrl.getValue().trimmed());
    if ((url.scheme() != "ws" && url.scheme() != "wss") || url.host().isEmpty())
    {
        qCWarning(chatterinoStreamerbot)
            << "The streamer.bot address must start with ws:// or wss://";
        return;
    }

    if (!this->pool_)
    {
        this->pool_ = std::make_unique<WebSocketPool>("streamer.bot");
    }
    this->socket_ = this->pool_->createSocket(
        {.url = url, .headers = {}},
        std::make_unique<StreamerbotListener>(this, ++this->generation_));
}

void StreamerbotAds::disconnectSocket()
{
    ++this->generation_;
    this->scheduleTimer_.stop();
    this->socket_.close();
    this->socket_ = {};
}

void StreamerbotAds::handleClosed(int generation)
{
    if (generation != this->generation_)
    {
        return;
    }
    this->scheduleTimer_.stop();
    this->connectTimer_.start(RECONNECT_DELAY);
}

void StreamerbotAds::handleMessage(int generation, const QByteArray &data)
{
    if (generation != this->generation_)
    {
        return;
    }

    const auto message = QJsonDocument::fromJson(data).object();
    if (message["request"].toString() == "Hello")
    {
        const auto auth = message["authentication"].toObject();
        if (auth.isEmpty())
        {
            this->subscribe();
            return;
        }
        const auto secret =
            sha256Base64(getSettings()->streamerbotPassword.getValue() +
                         auth["salt"].toString());
        this->send({
            {"request", "Authenticate"},
            {"id", "auth"},
            {"authentication",
             sha256Base64(secret + auth["challenge"].toString())},
        });
        return;
    }

    if (message["id"].toString() == "auth")
    {
        if (message["status"].toString() == "ok")
        {
            this->subscribe();
        }
        else
        {
            qCWarning(chatterinoStreamerbot)
                << "streamer.bot rejected the WebSocket password";
        }
        return;
    }

    if (this->tracker_.handleMessage(message, QDateTime::currentDateTimeUtc()))
    {
        this->warningChanged.invoke();
    }
}

void StreamerbotAds::send(const QJsonObject &message)
{
    this->socket_.sendText(
        QJsonDocument(message).toJson(QJsonDocument::Compact));
}

void StreamerbotAds::subscribe()
{
    this->send({
        {"request", "Subscribe"},
        {"id", "subscribe"},
        {"events", QJsonObject{{"General", QJsonArray{"Custom"}}}},
    });
    this->send({
        {"request", "DoAction"},
        {"action", QJsonObject{{"name", SCHEDULE_ACTION}}},
        {"id", "ad-schedule"},
    });
    this->scheduleTimer_.start();
}

}  // namespace chatterino
