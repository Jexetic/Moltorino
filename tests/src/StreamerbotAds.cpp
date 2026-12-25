#include "providers/moltorino/StreamerbotAds.hpp"

#include "Test.hpp"

#include <QJsonDocument>

using namespace chatterino;

namespace {

const QDateTime NOW =
    QDateTime::fromString("2026-12-25T04:00:00Z", Qt::ISODate);

QJsonObject json(const char *text)
{
    const auto object = QJsonDocument::fromJson(text).object();
    EXPECT_FALSE(object.isEmpty()) << text;
    return object;
}

QString title(const AdWarningTracker &tracker, const QDateTime &now)
{
    if (!tracker.current())
    {
        return {};
    }
    const auto text = describeAdWarning(*tracker.current(), now);
    return text ? text->title : QString();
}

}  // namespace

TEST(StreamerbotAds, UpcomingAd)
{
    AdWarningTracker tracker;
    ASSERT_TRUE(tracker.handleMessage(
        json(
            R"({"sbfeed":"UpcomingAd","adLength":90,"minutes":5,"nextAdAt":"2026-12-25T04:05:00Z","snoozesLeft":2})"),
        NOW));

    auto text = describeAdWarning(*tracker.current(), NOW);
    ASSERT_TRUE(text);
    ASSERT_EQ(text->title, "Ad break in 5:00");
    ASSERT_EQ(text->details,
              QString(u"Ads \u00b7 90s long \u00b7 2 snoozes left"));
    ASSERT_DOUBLE_EQ(text->fractionLeft, 1);

    text = describeAdWarning(*tracker.current(), NOW.addSecs(240));
    ASSERT_TRUE(text);
    ASSERT_EQ(text->title, "Ad break in 1:00");
    ASSERT_DOUBLE_EQ(text->fractionLeft, 0.2);

    ASSERT_FALSE(describeAdWarning(*tracker.current(), NOW.addSecs(300)));
}

TEST(StreamerbotAds, TimeFormats)
{
    // All of these are 04:05:00 UTC
    for (const auto *time :
         {"2026-12-25T04:05:00Z", "2026-12-25 04:05:00", "2026-12-25T04:05:00",
          "2026-12-25T04:05:00.0000000Z", "2026-12-24T23:05:00-05:00"})
    {
        AdWarningTracker tracker;
        QJsonObject message{{"sbfeed", "UpcomingAd"}, {"nextAdAt", time}};
        ASSERT_TRUE(tracker.handleMessage(message, NOW));
        ASSERT_EQ(title(tracker, NOW), "Ad break in 5:00") << time;
    }

    // Without a time, the minutes are used
    AdWarningTracker tracker;
    ASSERT_TRUE(tracker.handleMessage(
        json(R"({"sbfeed":"UpcomingAd","minutes":3})"), NOW));
    ASSERT_EQ(title(tracker, NOW), "Ad break in 3:00");
}

TEST(StreamerbotAds, Snooze)
{
    AdWarningTracker tracker;

    // The first count and a rising count aren't snoozes
    ASSERT_FALSE(tracker.handleMessage(
        json(R"({"sbfeed":"AdSchedule","snoozeCount":2})"), NOW));
    ASSERT_FALSE(tracker.handleMessage(
        json(R"({"sbfeed":"AdSchedule","snoozeCount":3})"), NOW));

    ASSERT_TRUE(tracker.handleMessage(
        json(
            R"({"sbfeed":"AdSchedule","snoozeCount":2,"nextAdAt":"2026-12-25T04:10:00Z"})"),
        NOW));
    ASSERT_EQ(title(tracker, NOW),
              QString(u"Ad snoozed \u00b7 next ad in 10:00"));

    // Twitch doesn't always have the new time yet
    ASSERT_TRUE(tracker.handleMessage(
        json(R"({"sbfeed":"AdSchedule","snoozeCount":1})"), NOW));
    ASSERT_EQ(title(tracker, NOW),
              QString(u"Ad snoozed \u00b7 waiting for the new ad time"));
    ASSERT_EQ(title(tracker, NOW.addSecs(60)), "");
}

TEST(StreamerbotAds, AdRun)
{
    // Wrapped in a General.Custom event, as an object and as a string
    for (
        const auto *message :
        {R"({"event":{"source":"General","type":"Custom"},"data":{"sbfeed":"AdRun","adLength":90}})",
         R"({"event":{"source":"General","type":"Custom"},"data":{"data":"{\"sbfeed\":\"AdRun\",\"adLength\":90}"}})"})
    {
        AdWarningTracker tracker;
        ASSERT_TRUE(tracker.handleMessage(json(message), NOW)) << message;
        ASSERT_EQ(title(tracker, NOW.addSecs(20)),
                  QString(u"Ad break running \u00b7 1:10 left"));
        ASSERT_EQ(title(tracker, NOW.addSecs(90)), "");
    }
}

TEST(StreamerbotAds, IgnoresOtherMessages)
{
    AdWarningTracker tracker;
    ASSERT_FALSE(tracker.handleMessage(
        json(R"({"event":{"source":"Twitch","type":"UpcomingAd"},"data":{}})"),
        NOW));
    ASSERT_FALSE(tracker.handleMessage(
        json(R"({"id":"subscribe","status":"ok"})"), NOW));
    ASSERT_FALSE(tracker.current());
}
