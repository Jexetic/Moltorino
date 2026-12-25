#pragma once

#include "providers/moltorino/StreamerbotAds.hpp"
#include "widgets/BaseWidget.hpp"

#include <pajlada/signals/signalholder.hpp>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QVBoxLayout>

#include <optional>

namespace chatterino {

class Split;
class SvgButton;

/// Counts down to the streamer's own ad breaks. Unlike the other banners, it's
/// never swapped out for another one.
class AdBanner : public BaseWidget
{
    Q_OBJECT

public:
    explicit AdBanner(Split *split, QWidget *parent = nullptr);

    void setWarning(const std::optional<AdWarning> &warning);

protected:
    void scaleChangedEvent(float scale) override;
    void themeChangedEvent() override;
    void showEvent(QShowEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void updateCountdown();
    void updateLabelStyles();
    bool isDismissed() const;

    Split *split_{};
    SvgButton *icon_{};
    QLabel *detailsLabel_{};
    QLabel *titleLabel_{};
    SvgButton *closeButton_{};
    QVBoxLayout *rootLayout_{};
    QHBoxLayout *topLayout_{};

    std::optional<AdWarning> warning_;
    std::optional<AdWarning> dismissedWarning_;
    double fractionLeft_ = 0;
    QTimer timer_;
    pajlada::Signals::SignalHolder signalHolder_;
};

}  // namespace chatterino
