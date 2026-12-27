#include "ui/ThemeIconWidgets.h"
#include "build-config.h"

#if BUILD_MULTIMEDIA

#include "AttachedVideoFile.h"

#include <QAction>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QEvent>
#include <QLayout>
#include <QMenu>
#include <QPointer>
#include <QSizePolicy>
#include <QStyle>
#include <QToolButton>
#include <QTimer>

#include <algorithm>
#include <utility>

#include <qitevideoframe_p.h>
#include <qitevideo.h>

#include "AttachmentMediaOpener.h"
#include "AttachedImageFile.h"
#include "AttachmentSaveFile.h"
#include "backend/AttachmentService.h"
#include "backend/types/BackendFile.h"
#include "ui_AttachedVideoFile.h"

namespace Mattermost {
namespace {

// Keep the save action with the player, not the message. A detached qite
// window remains fully functional after the original post was pruned.
class AttachmentMediaMenu final : public QObject
{
public:
    AttachmentMediaMenu(AttachmentService& attachments, QUrl source,
                            QString fileName, QWidget* player)
        : QObject(player)
        , _attachments(&attachments)
        , _source(std::move(source))
        , _fileName(std::move(fileName))
    {
        if (auto* frame = player->findChild<QWidget*>(
                QStringLiteral("qite-video-frame"))) {
            frame->installEventFilter(this);
        }
        if (auto* artwork = player->findChild<QWidget*>(
                QStringLiteral("qite-audio-artwork"))) {
            artwork->installEventFilter(this);
        }
        // Compact inline audio has no visible frame/artwork. Preserve the
        // attachment's Save as... menu on the transport controls and their
        // interactive children, without coupling Qite to file storage.
        if (auto* controls = player->findChild<QWidget*>(
                QStringLiteral("qite-video-controls"))) {
            controls->installEventFilter(this);
            for (auto* child : controls->findChildren<QWidget*>())
                child->installEventFilter(this);
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (!event || event->type() != QEvent::ContextMenu) {
            return QObject::eventFilter(watched, event);
        }
        auto* target = qobject_cast<QWidget*>(watched);
        if (!target) return false;
        auto* menu = new QMenu(target);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        if (auto* player = qobject_cast<QWidget*>(parent())) {
            for (auto* action : player->findChildren<QAction*>(QStringLiteral("inlineVideoAction")))
                menu->addAction(action);
        }
        auto* save = menu->addAction(AttachedVideoFile::tr("Save attachment as…"));
        save->setEnabled(_attachments);
        const QPointer<QWidget> owner(target);
        connect(save, &QAction::triggered, this, [this, owner] {
            if (_attachments && owner) saveAs(owner);
        });
        menu->popup(static_cast<QContextMenuEvent*>(event)->globalPos());
        return true;
    }

private:
    void saveAs(QWidget* player)
    {
        if (!_attachments) return;
        const QString cached =
            AttachmentMediaOpener::instance(*_attachments).cachedFilePath(_source);
        AttachmentSaveFile::chooseAndSave(
            *_attachments, _source.path().mid(1), _fileName, player->window(), cached);
    }

    QPointer<AttachmentService> _attachments;
    QUrl _source;
    QString _fileName;
};

} // namespace

AttachedVideoFile::AttachedVideoFile(
    AttachmentService& attachments, const BackendFile& file, bool audio, QWidget* parent)
    : QWidget(parent)
    , _attachments(attachments)
    , _fileId(file.id)
    , _fileName(file.name)
    , _source(AttachmentMediaOpener::sourceFor(file))
    , _audio(audio)
    , _ui(new Ui::AttachedVideoFile)
{
    _ui->setupUi(this);
    _ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
    _ui->verticalLayout->setSpacing(4);
    _ui->videoName->setText(_fileName);
    _ui->videoName->setTextInteractionFlags(Qt::TextSelectableByMouse);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    // The filename must not force a 4K-wide item when the attachment title
    // happens to be longer than its video preview.
    _ui->videoName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    _launch = new ThemeToolButton(this);
    _launch->setObjectName(QStringLiteral("attachmentMediaLaunch"));
    _launch->setAutoRaise(true);
    _launch->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    _launch->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
    _launch->setCursor(Qt::PointingHandCursor);
    _launch->setFocusPolicy(Qt::StrongFocus);
    _ui->verticalLayout->addWidget(_launch, 0, Qt::AlignLeft);
    connect(_launch, &QToolButton::clicked, this, &AttachedVideoFile::openMedia);
    if (_audio) {
        openMedia();
    } else {
        connect(&_attachments, &AttachmentService::mediaMetadataChanged, this,
                [this](const QString& id, const QVariantMap& fields) {
            const QSize size(fields.value(QStringLiteral("videoWidth")).toInt(),
                             fields.value(QStringLiteral("videoHeight")).toInt());
            if (id != _fileId || size.isEmpty() || _videoSize == size)
                return;
            _videoSize = size;
            if (_player && _player->parentWidget() == this) {
                updateInlinePlayerSize();
                _ui->verticalLayout->invalidate();
                _ui->verticalLayout->activate();
                updateGeometry();
                emit dimensionsChanged();
            }
        });
        _attachments.requestMediaMetadata(_fileId);
        syncPresentation();
    }
}

AttachedVideoFile::~AttachedVideoFile()
{
    // QWidget deletes its children *after* this destructor returns. The
    // QVideoPlayer::destroyed signal would otherwise run syncPresentation()
    // while the button has already been deleted by QWidget's teardown.
    // Detach our observer now, before any child starts destructing.
    if (_controls)
        _controls->removeEventFilter(this);
    if (_player) {
        _player->removeEventFilter(this);
        QObject::disconnect(_player, nullptr, this, nullptr);
    }
    // A detached player belongs to qite's top-level window, not this card.
    delete _ui;
}

void AttachedVideoFile::openInWindow(AttachmentService& attachments, const BackendFile& file)
{
    AttachedImageFile::openPreview(attachments, file.id, file.name, {}, file.mimeType, file.extension, nullptr);
}

void AttachedVideoFile::openMedia()
{
    if (_player) {
        if (_player->parentWidget() != this) {
            QWidget* floating = _player->window();
            floating->show();
            floating->raise();
            floating->activateWindow();
        }
        return;
    }

    const QPointer<AttachedVideoFile> guard(this);
    auto fullscreen = [guard] {
        if (guard) guard->showViewer(true);
    };
    QWidget* player = ITEVideoController::createPlayer(
        _source, &AttachmentMediaOpener::instance(_attachments), this, std::move(fullscreen), 0, _audio,
        _audio, !_audio); // Audio shows idle controls; only real album art warrants extra height.
    new AttachmentMediaMenu(_attachments, _source, _fileName, player);
    // qite paints into ordinary QWidget children, not QVideoWidget. The
    // surrounding chat sets a bounded, aspect-correct inline size; detached
    // and fullscreen windows are free to expand.
    player->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    _player = player;
    if (!_audio) {
        if (auto* frame = player->findChild<ITEVideoFrameWidget*>()) {
            connect(frame, &ITEVideoFrameWidget::videoSizeChanged,
                    this, [this](const QSize& size) {
                if (!size.isValid() || _videoSize == size) return;
                _videoSize = size;
                _attachments.updateMediaMetadata(_fileId, {{QStringLiteral("videoWidth"), size.width()},
                                                          {QStringLiteral("videoHeight"), size.height()}});
                updateInlinePlayerSize();
                if (_player && _player->parentWidget() == this) {
                    _ui->verticalLayout->invalidate();
                    _ui->verticalLayout->activate();
                    updateGeometry();
                    emit dimensionsChanged();
                }
            });
            if (!frame->videoSize().isEmpty())
                _videoSize = frame->videoSize();
        }
    }
    player->installEventFilter(this);
    if (auto* controls = player->findChild<QWidget*>(QStringLiteral("qite-video-controls"))) {
        _controls = controls;
        controls->installEventFilter(this);
    }
    connect(player, &QObject::destroyed, this, [this] {
        _player = nullptr;
        syncPresentation();
        if (_audio)
            QTimer::singleShot(0, this, &AttachedVideoFile::openMedia);
    });
    _ui->verticalLayout->addWidget(player, 0, Qt::AlignLeft);
    updateInlinePlayerSize();
    player->show();
    syncPresentation();
}


void AttachedVideoFile::showViewer(bool fullscreen)
{
    if (!_player) return;
    if (_player->parentWidget() != this) {
        if (fullscreen) {
            auto* button = _player->window()->findChild<QToolButton*>(QStringLiteral("mediaFullscreen"));
            if (button) button->click();
        }
        return;
    }
    AttachedImageFile::openPreview(_attachments, _fileId, _fileName, {},
        _audio ? QStringLiteral("audio/unknown") : QStringLiteral("video/unknown"),
        {}, this, _player, fullscreen);
}

void AttachedVideoFile::syncVideoActions()
{
    if (_audio || !_player) return;
    if (_player->parentWidget() != this) {
        // The gallery has its own toolbar. Let the triggering action finish
        // before Qite unregisters the inline controls.
        if (_videoActions) {
            QTimer::singleShot(0, _videoActions, [actions = _videoActions, player = _player,
                                                  origin = QPointer<AttachedVideoFile>(this)] {
                if (!origin || player->parentWidget() != origin)
                    delete actions.data();
            });
        }
        return;
    }
    if (_videoActions) return;
    _videoActions = new QObject(_player);
    using Visibility = ITEVideoController::ControlVisibility;
    auto add = [this](const QString& id, const QString& title, Visibility visibility,
                      const QIcon& icon = {}) {
        auto* action = new QAction(icon, title, _videoActions);
        action->setObjectName(QStringLiteral("inlineVideoAction"));
        if (auto* button = ITEVideoController::addPlayerAction(_player, id, action, {}, visibility))
            button->setAccessibleName(title);
        return action;
    };
    auto* full = add(QStringLiteral("inlineVideoFullscreen"), tr("Full screen"),
                     Visibility::AlwaysVisible, ITEVideoController::fullscreenIcon(_player->palette(), false));
    connect(full, &QAction::triggered, this, [this] { showViewer(true); });

    const auto link = _attachments.originalFileUrl(_fileId).adjusted(
        QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
    if (link.isValid() && !link.host().isEmpty()) {
        auto* copy = add(QStringLiteral("inlineVideoCopyLink"), tr("Copy video link"), Visibility::Overflow);
        connect(copy, &QAction::triggered, this, [link] {
            QGuiApplication::clipboard()->setText(link.toString(QUrl::FullyEncoded));
        });
    }
    auto* window = add(QStringLiteral("inlineVideoWindow"), tr("Open in separate window"), Visibility::Overflow);
    connect(window, &QAction::triggered, this, [this] { showViewer(false); });
}

void AttachedVideoFile::saveAttachmentAs()
{
    AttachmentSaveFile::chooseAndSave(
        _attachments, _fileId, _fileName, this,
        AttachmentMediaOpener::instance(_attachments).cachedFilePath(_source));
}

void AttachedVideoFile::setAvailableWidth(int width)
{
    const int bounded = std::max(1, width);
    if (_availableWidth == bounded) return;
    _availableWidth = bounded;
    updateInlinePlayerSize();
}

void AttachedVideoFile::updateInlinePlayerSize()
{
    if (!_player || _player->parentWidget() != this) return;

    // Keep a readable timeline and transport buttons without stretching to
    // the entire chat width. The decoder's frame size determines the picture
    // aspect ratio; a modest 16:9 placeholder is used before the first frame.
    const int maxWidth = std::min(_availableWidth, _audio ? 460 : 640);
    const int minControlsWidth = std::min(maxWidth, _audio ? 340 : 360);
    const int controlsHeight = [this] {
        auto* controls = _player->findChild<QWidget*>(
            QStringLiteral("qite-video-controls"));
        return controls ? controls->sizeHint().height() : 36;
    }();

    QSize videoArea;
    if (_audio) {
        // Qite publishes this immediately and updates it when audio metadata
        // provides/removes a real cover. Never reserve space for fallback art.
        const bool hasArt = _player->property("qite-audio-artwork-visible").toBool();
        videoArea = QSize(std::max(1, maxWidth), hasArt ? 120 : 0);
    } else {
        const QSize frame = _videoSize.isValid() ? _videoSize : QSize(16, 9);
        videoArea = frame.scaled(QSize(std::max(1, maxWidth), 420),
                                 Qt::KeepAspectRatio);
        // Do not enlarge a small source just to fill the preview. The
        // toolbar may still require a wider black backing area.
        if (_videoSize.isValid()) {
            videoArea.setWidth(std::min(videoArea.width(), _videoSize.width()));
            videoArea.setHeight(std::min(videoArea.height(), _videoSize.height()));
        }
    }
    const int width = std::max(minControlsWidth, videoArea.width());
    const int height = videoArea.height() + controlsHeight;
    const QSize target(width, height);
    _player->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    if (_player->size() != target || _player->minimumSize() != target
        || _player->maximumSize() != target) {
        _player->setFixedSize(target);
        _player->updateGeometry();
    }
}

bool AttachedVideoFile::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == _controls && event && event->type() == QEvent::LayoutRequest
        && _player && _player->parentWidget() == this && !_resizePending) {
        // Qite may change toolbar metrics after polish or moving actions into
        // overflow. Read its final size hint after the layout event completes.
        _resizePending = true;
        QTimer::singleShot(0, this, [this] {
            _resizePending = false;
            if (!_player || _player->parentWidget() != this)
                return;
            const auto previous = _player->size();
            updateInlinePlayerSize();
            if (_player->size() != previous) {
                _ui->verticalLayout->invalidate();
                _ui->verticalLayout->activate();
                updateGeometry();
                emit dimensionsChanged();
            }
        });
    }
    if (watched == _player && event) {
        if (event->type() == QEvent::ParentChange) {
            // Returning a borrowed player requires reattaching its layout,
            // not merely restoring the QWidget parent.
            syncPresentation();
        } else if (_audio && event->type() == QEvent::DynamicPropertyChange
                   && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName()
                      == QByteArrayLiteral("qite-audio-artwork-visible")
                   && _player->parentWidget() == this) {
            // Embedded ID3 cover art may arrive after playback starts.
            // Resize the row before the next paint; no timer or model reset.
            updateInlinePlayerSize();
            _ui->verticalLayout->invalidate();
            _ui->verticalLayout->activate();
            updateGeometry();
            emit dimensionsChanged();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void AttachedVideoFile::syncPresentation()
{
    syncVideoActions();
    const bool inlinePlayer = _player && _player->parentWidget() == this;
    if (inlinePlayer && _ui->verticalLayout->indexOf(_player) < 0) {
        // Qite has just returned the detached player. Its QWidget parent has
        // changed, but it is not yet managed by our QVBoxLayout.
        _ui->verticalLayout->addWidget(_player, 0, Qt::AlignLeft);
        _player->show();
    }

    if (_player) {
        if (inlinePlayer) {
            updateInlinePlayerSize();
        } else {
            // Pop-out/fullscreen must not inherit the chat's fixed geometry.
            _player->setMinimumSize(0, 0);
            _player->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            _player->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        }
    }

    const bool detached = _player && !inlinePlayer;
    const QString title = detached ? tr("Show media window")
        : _audio ? tr("Play audio") : tr("Play video");
    _launch->setText(title);
    _launch->setToolTip(title);
    _launch->setVisible(!inlinePlayer);

    // The attachment row and the outer PostWidget measure this hierarchy
    // immediately after dimensionsChanged(). Make the layout geometry valid
    // first; they must never see the pre-player height.
    _ui->verticalLayout->invalidate();
    _ui->verticalLayout->activate();
    updateGeometry();
    emit dimensionsChanged();
}

} // namespace Mattermost

#endif // BUILD_MULTIMEDIA
