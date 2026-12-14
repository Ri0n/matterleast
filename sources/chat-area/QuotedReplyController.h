#pragma once

#include <QObject>
#include <QString>

#include "application/ComposerQuoteModel.h"

class QEvent;
class QToolButton;
class QWidget;

namespace Mattermost {

class BackendPost;
class ChatArea;
class OutgoingPostCreator;
class QuotedPostPreview;

/** Owns the compact context preview displayed above the composer. */
class QuotedReplyController final : public QObject
{
public:
    static QuotedReplyController& instance(ChatArea& area);

    void begin(const BackendPost& post);
    void insertSelection(const BackendPost& post, const QString& selection);
    void cancel();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Mode {
        None,
        Reply,
        Editing
    };

    explicit QuotedReplyController(ChatArea& area);
    void ensureUi();
    void syncVisibility();
    void restoreReply(const QString& postId);
    void presentReply();

    ChatArea& area;
    QWidget* wrapper = nullptr;
    QWidget* previewRow = nullptr;
    QuotedPostPreview* preview = nullptr;
    QToolButton* cancelButton = nullptr;
    OutgoingPostCreator* editor = nullptr;
    ComposerQuoteModel quoteModel;
    Mode mode = Mode::None;
};

} // namespace Mattermost
