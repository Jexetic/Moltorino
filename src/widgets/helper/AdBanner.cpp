#include "widgets/helper/AdBanner.hpp"

#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/ThemeCustomization.hpp"
#include "widgets/buttons/SvgButton.hpp"
#include "widgets/splits/Split.hpp"

#include <QDateTime>
#include <QGraphicsOpacityEffect>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace chatterino {

namespace {

// Same metrics as PollBanner
constexpr int BASE_ICON_SIZE = 14;
constexpr int BASE_HEADER_FONT_SIZE = 11;
constexpr int BASE_TITLE_FONT_SIZE = 15;
constexpr int BASE_BAR_HEIGHT = 3;
constexpr int BASE_TOP_MARGIN = 4;
constexpr int BASE_BOTTOM_MARGIN = 7;
constexpr int BASE_SIDE_MARGIN = 8;
constexpr int BASE_SPACING = 3;
constexpr int BASE_HEADER_SPACING = 2;

constexpr const char *UPCOMING_TONE = "#ffb020";
constexpr const char *RUNNING_TONE = "#ff4d5e";

/// Two warnings with ad times this close together are for the same ad.
constexpr qint64 SAME_AD_SECONDS = 60;

int scaledInt(float value, int minimum = 0)
{
    return std::max(minimum, int(std::round(value)));
}

}  // namespace

AdBanner::AdBanner(Split *split, QWidget *parent)
    : BaseWidget(parent)
    , split_(split)
{
    this->setObjectName("AdBanner");
    this->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    this->rootLayout_ = new QVBoxLayout(this);
    this->topLayout_ = new QHBoxLayout();

    this->icon_ = new SvgButton(
        {
            .dark = ":/buttons/ads-darkMode.svg",
            .light = ":/buttons/ads-lightMode.svg",
        },
        this, QSize(2, 2));
    this->icon_->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *iconOpacity = new QGraphicsOpacityEffect(this);
    iconOpacity->setOpacity(0.55);
    this->icon_->setGraphicsEffect(iconOpacity);
    this->topLayout_->addWidget(this->icon_, 0, Qt::AlignBottom);

    this->detailsLabel_ = new QLabel(this);
    this->detailsLabel_->setAlignment(Qt::AlignLeft | Qt::AlignBottom);
    this->detailsLabel_->setSizePolicy(QSizePolicy::Ignored,
                                       QSizePolicy::Preferred);
    this->topLayout_->addWidget(this->detailsLabel_, 1, Qt::AlignBottom);

    this->closeButton_ = new SvgButton(
        {
            .dark = ":/buttons/cancel.svg",
            .light = ":/buttons/cancelDark.svg",
        },
        this, QSize(2, 2));
    this->closeButton_->setToolTip("Dismiss ad warning");
    this->topLayout_->addWidget(this->closeButton_, 0, Qt::AlignBottom);

    this->rootLayout_->addLayout(this->topLayout_);

    this->titleLabel_ = new QLabel(this);
    this->titleLabel_->setSizePolicy(QSizePolicy::Ignored,
                                     QSizePolicy::Preferred);
    this->rootLayout_->addWidget(this->titleLabel_);

    this->timer_.setInterval(1000);
    QObject::connect(&this->timer_, &QTimer::timeout, this, [this] {
        this->updateCountdown();
    });
    QObject::connect(this->closeButton_, &Button::leftClicked, this, [this] {
        this->dismissedWarning_ = this->warning_;
        this->updateCountdown();
    });

    getSettings()->pinBannerBackgroundColor.connect(
        [this](const QString &, auto) {
            this->update();
        },
        this->signalHolder_);

    this->hide();
}

void AdBanner::setWarning(const std::optional<AdWarning> &warning)
{
    this->warning_ = warning;
    this->updateCountdown();
}

void AdBanner::updateCountdown()
{
    const auto text = this->warning_ && !this->isDismissed()
                          ? describeAdWarning(*this->warning_,
                                              QDateTime::currentDateTimeUtc())
                          : std::nullopt;
    if (!text)
    {
        this->timer_.stop();
        this->hide();
        return;
    }

    this->detailsLabel_->setText(text->details);
    this->titleLabel_->setText(text->title);
    this->fractionLeft_ = text->fractionLeft;
    if (!this->timer_.isActive())
    {
        this->timer_.start();
    }
    this->show();
    this->update();
}

bool AdBanner::isDismissed() const
{
    // streamer.bot repeats the warning as the ad gets closer
    return this->dismissedWarning_ &&
           this->dismissedWarning_->state == this->warning_->state &&
           std::abs(this->dismissedWarning_->countdownTo.secsTo(
               this->warning_->countdownTo)) < SAME_AD_SECONDS;
}

void AdBanner::scaleChangedEvent(float scale)
{
    BaseWidget::scaleChangedEvent(scale);

    const int iconSize = scaledInt(BASE_ICON_SIZE * scale, 1);
    this->icon_->setFixedSize(iconSize, iconSize);
    this->closeButton_->setFixedSize(iconSize, iconSize);

    const int sideMargin = scaledInt(BASE_SIDE_MARGIN * scale);
    this->rootLayout_->setContentsMargins(
        sideMargin, scaledInt(BASE_TOP_MARGIN * scale), sideMargin,
        scaledInt(BASE_BOTTOM_MARGIN * scale));
    this->rootLayout_->setSpacing(scaledInt(BASE_SPACING * scale));
    this->topLayout_->setSpacing(scaledInt(BASE_HEADER_SPACING * scale));

    this->updateLabelStyles();
}

void AdBanner::themeChangedEvent()
{
    this->updateLabelStyles();
    this->icon_->setColor(this->theme->splits.header.text);
    this->closeButton_->setColor(this->theme->splits.header.text);
    this->update();
}

void AdBanner::showEvent(QShowEvent *event)
{
    BaseWidget::showEvent(event);
    this->scaleChangedEvent(this->scale());
}

void AdBanner::updateLabelStyles()
{
    const QColor text = this->theme->splits.header.text;
    this->detailsLabel_->setStyleSheet(
        QString("font-size: %1px; color: rgba(%2, %3, %4, 0.55);")
            .arg(scaledInt(BASE_HEADER_FONT_SIZE * this->scale(), 1))
            .arg(text.red())
            .arg(text.green())
            .arg(text.blue()));
    this->titleLabel_->setStyleSheet(
        QString("font-size: %1px; font-weight: bold; color: %2;")
            .arg(scaledInt(BASE_TITLE_FONT_SIZE * this->scale(), 1))
            .arg(text.name()));
}

void AdBanner::paintEvent(QPaintEvent * /*event*/)
{
    QPainter painter(this);

    const QColor customBackground(
        getSettings()->pinBannerBackgroundColor.getValue());
    painter.fillRect(this->rect(), customBackground.isValid()
                                       ? customBackground
                                       : this->theme->splits.header.background);

    const auto &appearance = this->theme->customization;
    if (appearance.foundation != ThemeFoundation::MoltorinoPolished ||
        !appearance.roundChat || appearance.cornerRadius() <= 0)
    {
        painter.setPen(this->split_->hasFocus()
                           ? this->theme->splits.header.focusedBorder
                           : this->theme->splits.header.border);
        painter.drawRect(0, 0, this->width() - 1, this->height() - 1);
    }

    if (!this->warning_)
    {
        return;
    }

    const int barHeight = scaledInt(BASE_BAR_HEIGHT * this->scale(), 2);
    const QRect bar(0, this->height() - barHeight, this->width(), barHeight);
    QColor track = this->theme->splits.header.border;
    track.setAlpha(80);
    painter.fillRect(bar, track);

    QRect filled = bar;
    filled.setWidth(int(std::round(bar.width() * this->fractionLeft_)));
    painter.fillRect(filled, this->warning_->state == AdWarning::State::Running
                                 ? QColor(RUNNING_TONE)
                                 : QColor(UPCOMING_TONE));
}

}  // namespace chatterino
