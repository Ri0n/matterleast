#include "ChatArea.h"

#include "ChatLogWidget.h"
#include "ui_ChatArea.h"

namespace Mattermost {

class ChatArea::ReadObservationHold
{
public:
    explicit ReadObservationHold(ChatArea& area) : area_(&area)
    {
        ++area_->readObservationHolds_;
    }

    ~ReadObservationHold()
    {
        if (area_ && --area_->readObservationHolds_ == 0)
            area_->refreshReadState();
    }

    ReadObservationHold(const ReadObservationHold&) = delete;
    ReadObservationHold& operator=(const ReadObservationHold&) = delete;

private:
    QPointer<ChatArea> area_;
};

std::shared_ptr<ChatArea::ReadObservationHold> ChatArea::holdReadObservation()
{
    return std::make_shared<ReadObservationHold>(*this);
}

void ChatArea::refreshReadState()
{
    // Navigation/presentation may require a re-check, but it never acknowledges
    // anything directly. ChatLogWidget applies the canonical lower-edge rule.
    if (ui && ui->listWidget) {
        ui->listWidget->refreshReadState();
    }
}

} // namespace Mattermost
