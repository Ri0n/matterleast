#pragma once

#include "build-config.h"

#if BUILD_MULTIMEDIA

#include <QPointer>
#include <QUrl>
#include <QWidget>

class QEvent;
class QToolButton;

namespace Ui {
class AttachedVideoFile;
}

namespace Mattermost {

class AttachmentService;
class BackendFile;

// Audio shows Qite's idle controls immediately; video creates its surface on demand.
// In both cases decoder and transfer start only on Play. A floating player is reparented
// into its own window and stays alive even if the owning message is destroyed.
class AttachedVideoFile final : public QWidget
{
    Q_OBJECT
public:
    explicit AttachedVideoFile(AttachmentService& attachments, const BackendFile& file,
                               bool audio, QWidget* parent = nullptr);
    ~AttachedVideoFile() override;

    // Called by the attachment list before measuring a QListWidgetItem.
    // Does not emit dimensionsChanged: the caller owns the layout pass.
    void setAvailableWidth(int width);
    // Shared save action for both the post context menu and detached player.
    void saveAttachmentAs();
    static void openInWindow(AttachmentService& attachments, const BackendFile& file);

signals:
    void dimensionsChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void openMedia();
    void showViewer(bool fullscreen);
    void syncVideoActions();
    void syncPresentation();
    void updateInlinePlayerSize();

    AttachmentService& _attachments;
    QString _fileId;
    QString _fileName;
    QUrl _source;
    bool _audio = false;
    QSize _videoSize;
    int _availableWidth = 560;
    Ui::AttachedVideoFile* _ui = nullptr;
    QToolButton* _launch = nullptr;
    QPointer<QWidget> _player;
    QPointer<QWidget> _controls;
    QPointer<QObject> _videoActions;
    bool _resizePending = false;
};

} // namespace Mattermost

#endif // BUILD_MULTIMEDIA
