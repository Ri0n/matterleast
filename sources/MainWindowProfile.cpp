#include "mainwindow.h"
#include "graphics/AvatarImage.h"
#include "graphics/AvatarService.h"
#include "backend/Account.h"
#include "backend/types/UserCustomStatus.h"
#include "options/MLOptions.h"
#include "Settings.h"
#include <QTimer>
#include "backend/emoji/EmojiInfo.h"

#include <QActionGroup>
#include <QBuffer>
#include <QRegularExpression>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui_mainwindow.h"
#include "backend/Backend.h"
#include "backend/CustomStatusValidation.h"
#include "application/UserProfileModel.h"
#include "backend/ActiveDirectory.h"
#include "ui/CustomStatusEditorDialog.h"
#include "backend/types/BackendUser.h"
#include "info-dialogs/UserProfileDialog.h"
#include "notifications/NotificationManager.h"
#include "ui/EmojiPresentation.h"
#include "ui/HoverEmoji.h"
#include "ui/PresenceAvatarLabel.h"

namespace Mattermost {

void MainWindow::setProfileBackend(Backend* source)
{
    // Discard only subscriptions; header widgets and their layout survive.
    // This context is deliberately independent of the navigation/session
    // owner, so choosing a server need not change the current conversation.
    delete _profileSubscriptions;
    _profileSubscriptions = nullptr;
    auto* avatar = ui->usericon_label;
    if (_profileBackend != source)
        avatar->setPixmap(QPixmap());
    _profileBackend = source;
    avatar->setConnectionIndicatorState(PresenceAvatarLabel::ConnectionIndicatorState::None);
    if (!source || !source->getStorage().loginUser) {
        HoverEmoji::clear(ui->statusLabel);
        avatar->setPixmap(QPixmap());
        avatar->setStatus(QString());
        avatar->setToolTip(QString());
        avatar->setEnabled(false);
        ui->statusLabel->setAccessibleName(QString());
        ui->statusLabel->hide();
        ui->statusLabel->setContentsMargins(0, 0, 0, 0);
        ui->statusLabel->clear();
        ui->statusLabel->setToolTip(QString());
        return;
    }
    avatar->setEnabled(true);
    _profileSubscriptions = new QObject(this);
    auto* context = _profileSubscriptions;
    auto* user = source->getStorage().loginUser;
    const auto refresh = [this] { refreshProfileHeader(); };
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (auto* directory = ActiveDirectory::forSession(source))
        connect(directory, &ActiveDirectory::changed, context, refresh);
#endif
    connect(user, &BackendUser::onCustomStatusChanged, context, refresh);
    auto* expiry = new QTimer(context);
    expiry->setSingleShot(true);
    expiry->setTimerType(Qt::PreciseTimer);
    connect(expiry, &QTimer::timeout, context, refresh);
    connect(user, &BackendUser::onStatusChanged, context, refresh);
    connect(user, &BackendUser::onAvatarChanged, context, refresh);
    connect(source, &Backend::onOwnCustomStatusChanged, context, refresh);
    if (auto* account = navigationAccount(ui->channelList->accountIdForBackend(source)))
        connect(&account->emojiRegistry(), &EmojiRegistry::customEmojiAdded, context, refresh);
    connect(source, &QObject::destroyed, context, [this] { setProfileBackend(nullptr); });
    const auto connectionChanged = [avatar](WebSocketConnector::ConnectionState state) {
        using Indicator = PresenceAvatarLabel::ConnectionIndicatorState;
        Indicator value = Indicator::None;
        if (state == WebSocketConnector::ConnectionState::Connecting)
            value = Indicator::Connecting;
        else if (state == WebSocketConnector::ConnectionState::WaitingForReconnect)
            value = Indicator::WaitingForReconnect;
        avatar->setConnectionIndicatorState(value);
    };
    connect(source, &Backend::onWebSocketConnectionStateChanged, context, connectionChanged);
    connectionChanged(source->webSocketConnectionState());
    refreshProfileHeader();
    if (auto* account = navigationAccount(ui->channelList->accountIdForBackend(source)); account)
        AvatarService::forAccount(*account)->ensureAvatar(*user);
}

void MainWindow::refreshProfileHeader()
{
    Backend* source = _profileBackend.data();
    const BackendUser* user = source ? source->getStorage().loginUser : nullptr;
    if (!user) return;
    auto* avatar = ui->usericon_label;
    const bool compact = MLOptions::instance()->value<bool>(TOP_RIGHT_TOOLBAR, false);
    avatar->setStatus(user->status);
    const QPixmap pixmap = avatarPixmap(user->avatar);
    if (!pixmap.isNull() || user->avatar.isNull())
        avatar->setPixmap(pixmap);
    const QString displayName = user->getDisplayName().trimmed();
    const QString accountName = user->username.trimmed();
    QStringList identity;
    if (!displayName.isEmpty()) identity.push_back(displayName);
    if (!accountName.isEmpty()
        && displayName.compare(accountName, Qt::CaseInsensitive) != 0)
        identity.push_back(QStringLiteral("@") + accountName);
    avatar->setToolTip(identity.join(QLatin1Char('\n')));

    HoverEmoji::clear(ui->statusLabel);
    auto custom = user->props.customStatus;
    if (UserCustomStatus::isExpired(*user))
        custom = {};
    if (auto* timer = _profileSubscriptions ? _profileSubscriptions->findChild<QTimer*>() : nullptr) {
        timer->stop();
        const auto deadline = QDateTime::fromString(custom.expiresAt, Qt::ISODate);
        if (deadline.isValid() && !custom.expiresAt.startsWith(QStringLiteral("0001-01-01")))
            timer->start(int(qBound(qint64(1), QDateTime::currentDateTime().msecsTo(deadline), qint64(86400000))));
    }
    auto* status = ui->statusLabel;
    status->setToolTip(custom.text.isEmpty() ? QString()
        : QStringLiteral("<qt>%1</qt>").arg(custom.text.toHtmlEscaped()));
    status->setAccessibleName(custom.text.isEmpty() ? custom.emoji : custom.text);
    const QFont statusFont = ui->lefttop_frame->font();
    const bool emojiOnly = !compact && isEmojiOnlyCustomStatus(custom.emoji, custom.text);
    const auto mode = emojiOnly ? EmojiPresentation::Mode::StatusJumbo : EmojiPresentation::Mode::StatusInline;
    const int available = ui->lefttop_frame->minimumHeight() - 4;
    auto labelFont = emojiOnly ? EmojiPresentation::fontForMode(statusFont, mode) : statusFont;
    if (emojiOnly && QFontMetrics(labelFont).height() > available)
        labelFont.setPixelSize(qMax(1, available * 4 / 5));
    status->setFont(labelFont);
    const int imageExtent = emojiOnly ? qMin(available, EmojiPresentation::StatusJumboExtent)
                                      : EmojiPresentation::extent(statusFont, mode);
    ui->statusLabel->setContentsMargins(compact || custom.emoji.isEmpty() ? 0 : 8, 0, 0, 0);
    auto* account = navigationAccount(ui->channelList->accountIdForBackend(source));
    auto* registry = account ? &account->emojiRegistry() : nullptr;
    const auto presentation = registry ? registry->resolveByName(custom.emoji)
                                       : EmojiInfo::resolveBuiltInByName(custom.emoji);
    if (custom.emoji.isEmpty() || (compact && !presentation)) {
        status->setText(compact ? QString() : custom.text);
        if (compact && !custom.text.isEmpty())
            avatar->setToolTip(avatar->toolTip() + QLatin1Char('\n') + custom.text);
        return;
    }
    QString icon = presentation ? presentation->unicodeString
                                : QStringLiteral(":%1:").arg(custom.emoji.toHtmlEscaped());
    if (icon.contains(QStringLiteral("<img"), Qt::CaseInsensitive)) {
        icon = EmojiPresentation::normalizeHtml(icon, statusFont, mode, registry, imageExtent);
    } else {
        icon = icon.toHtmlEscaped();
        if (!emojiOnly && presentation) {
            const QFont font = EmojiPresentation::fontForMode(
                statusFont, EmojiPresentation::Mode::StatusInline);
            const QString size = font.pointSizeF() > 0
                ? QString::number(font.pointSizeF()) + QStringLiteral("pt")
                : QString::number(font.pixelSize()) + QStringLiteral("px");
            icon = QStringLiteral("<span style=\"font-size:%1;\">%2</span>").arg(size, icon);
        }
    }
    const QString message = compact || custom.text.isEmpty()
        ? QString() : QStringLiteral(" ") + custom.text.toHtmlEscaped();
    const auto html = QStringLiteral("<span>%1%2</span>").arg(icon, message);
    ui->statusLabel->setText(html);
    if (!presentation)
        return;
    const auto imageSource = EmojiRaster::sourcePath(EmojiRegistry::presentationImagePath(*presentation));
    if (imageSource.isEmpty())
        return;
    const auto size = EmojiPresentation::imageSize(imageSource, imageExtent, false);
    static const QRegularExpression sourceExpression(
        QStringLiteral(R"(\bsrc\s*=\s*["']([^"']+)["'])"));
    const auto match = sourceExpression.match(html);
    if (!match.hasMatch())
        return;
    QLabel* label = ui->statusLabel;
    // QLabel owns a private rich-text document. Replace only the inline image
    // URL; keep the status text and its established geometry unchanged.
    HoverEmoji::bind(label, imageSource, size,
                     [label, html, match](const QPixmap& frame) {
        if (frame.isNull()) {
            label->setText(html);
            return;
        }
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !frame.save(&buffer, "PNG"))
            return;
        QString current = html;
        current.replace(match.capturedStart(1), match.capturedLength(1),
                        QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64()));
        label->setText(current);
    }, [label, size, compact] {
        const auto rect = label->contentsRect();
        return QRect(compact ? rect.center().x() - size.width() / 2 : rect.left() + label->margin(), rect.center().y() - size.height() / 2,
                     size.width(), size.height());
    }, true);
}

void MainWindow::reportStatusResult(bool success, const QString& reason)
{
    // A transport restart deliberately cancels old-route replies. The
    // server may already have processed such a mutation, so a canceled
    // response is not a user-facing status error.
    if (success || reason.isEmpty()) {
        return;
    }
    // Use the same native notification path as other application messages.
    // An empty activation target avoids raising/activating the main window.
    notificationManager->show(tr("Status update failed"), reason,
                              NotificationTarget {});
}

void MainWindow::on_usericon_label_clicked()
{
    // A late network recovery or session reset can temporarily leave the
    // profile widget alive without a logged-in user. getLoginUser()
    // dereferences that pointer, so inspect it before opening the menu.
    const QPointer<Backend> source = _profileBackend;
    if (!source) return;
    const BackendUser* userPtr = source->getStorage().loginUser;
    if (!userPtr || userPtr->id.isEmpty()) {
        return;
    }
    const BackendUser& user = *userPtr;

    QMenu menu(this);
    auto* title = menu.addAction(tr("Availability"));
    title->setEnabled(false);

    QActionGroup availability(&menu);
    availability.setExclusive(true);
    const struct { const char* value; const char* title; } statuses[] = {
        {"online", QT_TR_NOOP("Online")},
        {"away", QT_TR_NOOP("Away")},
        {"dnd", QT_TR_NOOP("Do not disturb")},
        {"offline", QT_TR_NOOP("Offline")},
    };
    for (const auto& option : statuses) {
        const QString value = QString::fromLatin1(option.value);
        QAction* item = menu.addAction(tr(option.title));
        item->setCheckable(true);
        item->setChecked(user.status == value);
        availability.addAction(item);
        connect(item, &QAction::triggered, this, [this, source, value] {
            if (!source) return;
            QPointer<MainWindow> guard(this);
            source->setOwnAvailability(value, [guard](bool ok, const QString& error) {
                if (guard) guard->reportStatusResult(ok, error);
            });
        });
    }

    menu.addSeparator();
    const QString currentCustom = user.props.customStatus.text;
    const QString currentEmoji = user.props.customStatus.emoji;
    const bool hasCustomStatus = hasCustomStatusContent(currentEmoji, currentCustom);
    if (hasCustomStatus) {
        const QString summary = currentCustom.isEmpty()
            ? tr(":%1:").arg(currentEmoji) : currentCustom;
        QAction* current = menu.addAction(tr("Custom: %1").arg(summary));
        current->setEnabled(false);
    }

    QAction* setCustom = menu.addAction(tr("Set a custom status…"));
    connect(setCustom, &QAction::triggered, this, [this, source] {
        if (!source || !source->getStorage().loginUser) return;
        auto* account = navigationAccount(ui->channelList->accountIdForBackend(source.data()));
        if (!account) return;
        CustomStatusEditorDialog editor(account->emojiRegistry(), source.data(),
                                        source->getLoginUser().props.customStatus, this);
        connect(source, &QObject::destroyed, &editor, &QDialog::reject);
        connect(source, &Backend::sessionEnding, &editor, &QDialog::reject);
        QPointer<CustomStatusEditorDialog> editorGuard(&editor);
        QPointer<MainWindow> mainWindowGuard(this);
        editor.setRemoveRecentCallback(
            [source, mainWindowGuard](const BackendUserCustomStatus& status,
                                    std::function<void(bool)> done) {
                if (!source) { done(false); return; }
                source->removeRecentCustomStatus(status,
                    [mainWindowGuard, done](bool ok, const QString& error) {
                        if (mainWindowGuard)
                            mainWindowGuard->reportStatusResult(ok, error);
                        done(ok);
                    });
            });
        source->retrieveRecentCustomStatuses(
            [editorGuard](QVector<BackendUserCustomStatus> statuses) {
                if (editorGuard)
                    editorGuard->setRecentStatuses(statuses);
            });

        if (editor.exec() != QDialog::Accepted || !source)
            return;
        const QString emoji = editor.statusEmoji();
        const QString message = editor.statusText();
        auto finished = [mainWindowGuard](bool ok, const QString& error) {
            if (mainWindowGuard)
                mainWindowGuard->reportStatusResult(ok, error);
        };
        UserProfileModel::applyCustomStatus(*source,
            {emoji, message, editor.statusDuration(), editor.statusExpiresAt()}, finished);
    });

    QAction* clear = menu.addAction(tr("Clear custom status"));
    clear->setEnabled(hasCustomStatus);
    connect(clear, &QAction::triggered, this, [this, source] {
        if (!source) return;
        QPointer<MainWindow> guard(this);
        source->clearOwnCustomStatus([guard](bool ok, const QString& error) {
            if (guard) guard->reportStatusResult(ok, error);
        });
    });

    menu.addSeparator();
    QAction* profile = menu.addAction(tr("View profile…"));
    connect(profile, &QAction::triggered, this, [this, source] {
        if (source && source->getStorage().loginUser) {
            if (auto* account = navigationAccount(ui->channelList->accountIdForBackend(source.data())))
                UserProfileDialog::showTransient(*account, source->getLoginUser(), this);
        }
    });

    menu.exec(ui->usericon_label->mapToGlobal(QPoint(0, ui->usericon_label->height())));
}

} // namespace Mattermost
