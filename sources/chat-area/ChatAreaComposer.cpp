/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. If not, see https://www.gnu.org/licenses/.
 */

#include "ChatArea.h"

#include <algorithm>

#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QFont>
#include <QApplication>
#include <QTextDocument>
#include "Settings.h"
#include "options/MLOptions.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QLayout>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QScrollArea>
#include <QPalette>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextEdit>
#include <QTimer>

#include "ChatLogWidget.h"
#include "FormattingToolbarOverlay.h"
#include "outgoing-post/ComposerPreviewMarkdown.h"
#include "post/MessageContentWidget.h"
#include "QuotedReplyController.h"
#include "outgoing-post/MentionAutocomplete.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/MentionGroupService.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "integrations/KTalkIntegration.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"
#include "ui_ChatArea.h"

namespace Mattermost {
namespace {

constexpr int LoadingIndicatorDelayMs = 150;
constexpr int ActionButtonExtent = 30;
constexpr int ActionIconExtent = 24;
constexpr int MentionSearchLimit = 25;
constexpr int MentionGroupSearchLimit = 60;
constexpr int ChannelReferenceSearchLimit = 25;

class MentionSearchState : public QObject
{
public:
    explicit MentionSearchState(QObject* parent)
        : QObject(parent)
    {
    }

    QString query;
    QVector<UserAutocompleteProfile> remoteInChannel;
    QVector<UserAutocompleteProfile> remoteOutOfChannel;
    QVector<MentionGroup> remoteGroups;
    quint64 generation = 0;
};

struct ChannelReferenceResult {
    QString name;
    QString displayName;
    QString purpose;
};

class ChannelReferenceSearchState : public QObject
{
public:
    explicit ChannelReferenceSearchState(QObject* parent)
        : QObject(parent)
    {
    }

    QString query;
    QVector<ChannelReferenceResult> remoteChannels;
    quint64 generation = 0;
};

} // namespace

void ChatArea::setupComposerUi()
{
    // Detach the formatting row from the footer layout: this overlay may
    // cover the log when editing, but never changes the log's viewport height.
    auto* formattingOverlay = new FormattingToolbarOverlay(
        *this, *ui->outgoingPostCreator, *ui->formattingToolbar,
        *ui->footerLayout);
    connect(ui->outgoingPostCreator,
            &MessageTextEditWidget::formattingToolbarVisibilityChanged,
            formattingOverlay, &FormattingToolbarOverlay::setExpanded);

    // Keep the formatting actions in their existing FlowLayout; the eye is a
    // separately aligned last control so wrapping cannot push it off the edge.
    auto* previewToggle = new ThemeIconButton(formattingOverlay->panel());
    previewToggle->setObjectName(QStringLiteral("composerMarkdownPreviewToggle"));
    previewToggle->setProperty(
        ThemeIconResourceProperty, QStringLiteral(":/icons/eye"));
    previewToggle->setCheckable(true);
    previewToggle->setFlat(true);
    previewToggle->setFocusPolicy(Qt::NoFocus);
    previewToggle->setFixedSize(30, 30);
    previewToggle->setIconSize(QSize(19, 19));
    previewToggle->setToolTip(tr("Show Markdown preview"));
    previewToggle->setAccessibleName(tr("Toggle Markdown preview"));

    auto* previewScroll = new QScrollArea(formattingOverlay->panel());
    previewScroll->setObjectName(QStringLiteral("composerMarkdownPreview"));
    previewScroll->setFrameShape(QFrame::NoFrame);
    previewScroll->setWidgetResizable(true);
    previewScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    previewScroll->setFocusPolicy(Qt::NoFocus);
    previewScroll->setBackgroundRole(QPalette::Window);
    previewScroll->setAutoFillBackground(true);
    previewScroll->viewport()->setBackgroundRole(QPalette::Window);
    previewScroll->viewport()->setAutoFillBackground(true);
    previewScroll->verticalScrollBar()->setFocusPolicy(Qt::NoFocus);
    auto* previewContent = new MessageContentWidget;
    previewContent->setObjectName(QStringLiteral("composerMarkdownPreviewContent"));
    // Insets belong to the scrolled CONTENT, not to the outer panel or
    // QScrollArea: the preview background remains flush with the toolbar,
    // while text, code blocks and inline images have breathing room.
    previewContent->layout()->setContentsMargins(10, 8, 10, 8);
    previewContent->setEmojiRegistry(&emojiRegistry());
    previewScroll->setWidget(previewContent);
    formattingOverlay->installPreview(*previewScroll, *previewToggle);

    // Only render while the preview is open. The debounce prevents rebuilding
    // nested quote/code widgets and decoding images on every keystroke.
    auto* previewTimer = new QTimer(formattingOverlay);
    previewTimer->setSingleShot(true);
    previewTimer->setInterval(120);
    auto* previewEditor = ui->outgoingPostCreator;
    connect(previewTimer, &QTimer::timeout, this,
            [previewEditor, previewContent] {
        const auto prepared = ComposerPreviewMarkdown::prepare(
            previewEditor->toPlainText(), previewEditor->previewAttachments());
        QSet<QString> imageIds;
        for (auto it = prepared.imagePaths.cbegin();
             it != prepared.imagePaths.cend(); ++it) {
            imageIds.insert(it.key());
        }
        previewContent->clear();
        previewContent->setInlineAttachmentContext(
            imageIds,
            [paths = prepared.imagePaths](
                const QString& fileId, bool,
                MessageContentWidget::InlineImageDataCallback callback) {
                QFile file(paths.value(fileId));
                callback(file.open(QIODevice::ReadOnly)
                    ? file.readAll() : QByteArray{});
            });
        previewContent->setMessage(prepared.markdown);
        // Browsing/scrolling the preview must not steal editor focus and
        // immediately dismiss the entire mouse-only formatting overlay.
        for (QTextEdit* edit : previewContent->findChildren<QTextEdit*>()) {
            edit->setFocusPolicy(Qt::NoFocus);
        }
        for (QPlainTextEdit* edit :
             previewContent->findChildren<QPlainTextEdit*>()) {
            edit->setFocusPolicy(Qt::NoFocus);
        }
    });
    const auto schedulePreview = [previewTimer, previewToggle] {
        if (previewToggle->isChecked()) {
            previewTimer->start();
        }
    };
    connect(previewEditor, &QTextEdit::textChanged,
            previewTimer, schedulePreview);
    connect(previewEditor, &OutgoingPostCreator::previewAttachmentsChanged,
            previewTimer, schedulePreview);
    connect(previewToggle, &QPushButton::toggled, this,
            [formattingOverlay, previewTimer, previewToggle](bool visible) {
        previewToggle->setToolTip(
            visible ? tr("Hide Markdown preview") : tr("Show Markdown preview"));
        formattingOverlay->setPreviewVisible(visible);
        if (visible) {
            previewTimer->start(0);
        } else {
            previewTimer->stop();
        }
    });

    auto configureActionButton = [](QPushButton& button) {
        button.setFixedSize(ActionButtonExtent, ActionButtonExtent);
        button.setCursor(Qt::PointingHandCursor);
    };

    ui->addEmojiButton->setText(QString());
    ui->addEmojiButton->setIconSize(QSize(ActionIconExtent, ActionIconExtent));
    configureActionButton(*ui->addEmojiButton);

    ui->attachButton->setText(QString());
    ui->attachButton->setIconSize(QSize(ActionIconExtent, ActionIconExtent));
    ui->attachButton->setToolTip(tr("Add"));
    ui->attachButton->setAccessibleName(tr("Add"));
    configureActionButton(*ui->attachButton);

    // Keep the composer surface compact: the paperclip is the single entry
    // point for things added to a message. QPushButton::setMenu() opens the
    // menu from the button's pressed path using QMenu::popup(), so this does not
    // introduce a nested event loop.
    auto* attachMenu = new QMenu(ui->attachButton);
    attachMenu->setObjectName(QStringLiteral("composerAttachMenu"));
    QAction* fileAction = attachMenu->addAction(tr("File…"));
    fileAction->setObjectName(QStringLiteral("composerAttachFileAction"));
    IconUtils::setMenuActionIcon(*fileAction,
                                 QStringLiteral(":/icons/menu-file"));
    QAction* pollAction = attachMenu->addAction(tr("Poll…"));
    pollAction->setObjectName(QStringLiteral("composerAttachPollAction"));
    IconUtils::setMenuActionIcon(*pollAction,
                                 QStringLiteral(":/icons/menu-poll"));
    connect(fileAction, &QAction::triggered,
            ui->outgoingPostCreator, &OutgoingPostCreator::onAttachButtonClick);
    connect(pollAction, &QAction::triggered,
            ui->outgoingPostCreator, &OutgoingPostCreator::createPoll);

    // KTalk is server-provided, so keep the action hidden until discovery says
    // this login exposes a compatible plugin. The same composer setup is used
    // for channels and thread windows; a thread passes its root id so the
    // meeting post appears in the context from which it was started.
    composerKTalkAction_ = attachMenu->addAction(tr("KTalk Meeting…"));
    composerKTalkAction_->setObjectName(QStringLiteral("composerKTalkAction"));
    composerKTalkAction_->setVisible(false);
    connect(composerKTalkAction_, &QAction::triggered, this, [this] {
        if (auto* transport = session())
            KTalkIntegration::instance(*transport).startMeeting(
                this, channel.id, isThread ? root_id : QString());
    });

    // Recreate palette-tinted icons before popup even if an inactive chat has
    // missed the OS theme transition. KTalk keeps its plugin-owned icon.
    connect(attachMenu, &QMenu::aboutToShow, attachMenu, [attachMenu] {
        IconUtils::refreshMenuActionIcons(*attachMenu);
    });
    ui->attachButton->setMenu(attachMenu);

    configureActionButton(*ui->sendButton);
    // The send slot also renders the voice-recording microphone. Match the
    // adjacent emoji button's logical icon size (including on HiDPI screens).
    ui->sendButton->setIconSize(ui->addEmojiButton->iconSize());
    QFont sendFont = ui->sendButton->font();
    if (sendFont.pointSizeF() > 0.0) {
        sendFont.setPointSizeF(sendFont.pointSizeF() + 2.0);
    } else if (sendFont.pixelSize() > 0) {
        sendFont.setPixelSize(sendFont.pixelSize() + 3);
    }
    ui->sendButton->setFont(sendFont);

    // No textual status belongs to the left of the input: it changes the
    // editor's horizontal geometry. Transient send and history-loading state
    // share the fixed attach-action slot, and persistent edit/reply state lives
    // above the editor as a compact context preview.
    ui->composerStatusLabel->hide();

    // The action buttons are owner-drawn by ThemeIconButton. Do not attach a
    // stylesheet merely to suppress Breeze's hover frame: QStyleSheetStyle was
    // also the source of stale inherited palette roles during theme changes.

    // Incoming post text and the composer share CHAT_FONT. Do not rely on
    // the designer's fixed editor font or on the application-wide default.
    auto* chatFontOption = MLOptions::instance()->optionObject<QString>(
        CHAT_FONT, QApplication::font().toString());
    const auto applyEditorFont = [this](const QString& serialized) {
        QFont selected;
        if (serialized.isEmpty() || !selected.fromString(serialized))
            selected = QApplication::font();
        ui->outgoingPostCreator->setFont(selected);
        ui->outgoingPostCreator->document()->setDefaultFont(selected);
        const int padding = std::max(
            2, QFontMetrics(selected).lineSpacing() * 2 / 5);
        ui->composerLayout->setContentsMargins(0, padding, 0, padding);
        ui->outgoingPostCreator->updateGeometry();
    };
    applyEditorFont(chatFontOption->value().toString());
    connect(chatFontOption, &MLOptionObject::changed, this,
            [applyEditorFont](const QVariant& value) {
        applyEditorFont(value.toString());
    });

    // The editor is the only vertically growing child. The other controls are
    // bottom-aligned in ChatArea.ui, so new lines grow upward from the action row.
    auto* mentionSearch = new MentionSearchState(ui->outgoingPostCreator);
    QPointer<MentionSearchState> mentionSearchGuard(mentionSearch);
    QPointer<OutgoingPostCreator> mentionEditorGuard(ui->outgoingPostCreator);
    InteractiveTextEdit::CompletionRule mentionRule;
    mentionRule.prefix = QStringLiteral("@");
    mentionRule.queryChanged =
        [this, mentionSearchGuard, mentionEditorGuard](const QString& query) {
        if (!mentionSearchGuard || !mentionEditorGuard) {
            return;
        }

        ++mentionSearchGuard->generation;
        mentionSearchGuard->query = query;
        mentionSearchGuard->remoteInChannel.clear();
        mentionSearchGuard->remoteOutOfChannel.clear();
        mentionSearchGuard->remoteGroups.clear();

        // InteractiveTextEdit also sends an empty query when completion ends.
        // Keep bare '@' local-only; once a prefix exists, mirror the official
        // client and issue the dedicated bounded autocomplete request for every
        // prefix. Stale responses are ignored by generation/query below.
        if (query.isEmpty()) {
            return;
        }

        const quint64 generation = mentionSearchGuard->generation;
        const QString channelTeamId = channel.team ? channel.team->id : QString();
        // DM/GM conversations still live inside the currently selected team
        // context in the Mattermost UI. Group mentions use that context, while
        // user autocomplete keeps its existing DM/GM behavior and does not send
        // an invalid in_team/in_channel pair for a direct channel.
        const QString groupTeamId = channelTeamId.isEmpty()
            ? teamContextId() : channelTeamId;
        const QString userChannelId =
            channelTeamId.isEmpty() ? QString() : channel.id;
        QPointer<ChatArea> areaGuard(this);

        const QPointer<Backend> requestSession(session());
        if (!requestSession) return;
        UserProfileService::instance(*requestSession).autocompleteUsers(
            query, channelTeamId, userChannelId, MentionSearchLimit,
            [areaGuard, requestSession, mentionSearchGuard, mentionEditorGuard,
             query, generation](UserAutocompleteResult result) mutable {
                if (!areaGuard || !requestSession || areaGuard->session() != requestSession.data()
                    || !mentionSearchGuard || !mentionEditorGuard
                    || generation != mentionSearchGuard->generation
                    || query != mentionSearchGuard->query) {
                    return;
                }

                mentionSearchGuard->remoteInChannel =
                    std::move(result.inChannel);
                mentionSearchGuard->remoteOutOfChannel =
                    std::move(result.outOfChannel);
                mentionEditorGuard->refreshCompletions();
            });

        // User autocomplete does not contain group mentions. Mattermost's
        // webapp performs a separate /groups search for every @ prefix, so do
        // the same here instead of relying only on the team-associated cache.
        MentionGroupService::instance(*requestSession).searchReferenceGroups(
            groupTeamId, query, channel.id, MentionGroupSearchLimit,
            [areaGuard, requestSession, mentionSearchGuard, mentionEditorGuard,
             query, generation](QVector<MentionGroup> groups) mutable {
                if (!areaGuard || !requestSession || areaGuard->session() != requestSession.data()
                    || !mentionSearchGuard || !mentionEditorGuard
                    || generation != mentionSearchGuard->generation
                    || query != mentionSearchGuard->query) {
                    return;
                }

                mentionSearchGuard->remoteGroups = std::move(groups);
                mentionEditorGuard->refreshCompletions();
            });
    };
    mentionRule.provider = [this, mentionSearchGuard] {
        using Candidate = InteractiveTextEdit::CompletionCandidate;
        QVector<Candidate> candidates;
        QSet<QString> seen;
        const QString query = mentionSearchGuard
            ? mentionSearchGuard->query : QString();

        const auto appendCandidate = [&candidates, &seen](Candidate candidate) {
            const QString key = candidate.insertText.toCaseFolded();
            if (key.isEmpty() || seen.contains(key)) {
                return;
            }
            seen.insert(key);
            candidates.push_back(std::move(candidate));
        };

        const auto appendSpecial = [&appendCandidate, this](const QString& name,
                                                             const QString& detail) {
            Candidate candidate;
            candidate.displayText = QStringLiteral("@") + name;
            candidate.insertText = name;
            candidate.detailText = detail;
            appendCandidate(std::move(candidate));
        };
        if (QStringLiteral("channel").startsWith(query, Qt::CaseInsensitive)) {
            appendSpecial(QStringLiteral("channel"), tr("Notify everyone in this channel"));
        }
        if (QStringLiteral("all").startsWith(query, Qt::CaseInsensitive)) {
            appendSpecial(QStringLiteral("all"), tr("Notify everyone in this channel"));
        }
        if (QStringLiteral("here").startsWith(query, Qt::CaseInsensitive)) {
            appendSpecial(QStringLiteral("here"), tr("Notify online members in this channel"));
        }

        const QString teamId = teamContextId();
        if (!teamId.isEmpty() && session()) {
            auto& groupService = MentionGroupService::instance(*session());
            QVector<const MentionGroup*> groups;
            const QHash<QString, QString> groupIds = groupService.mentionIds(teamId);
            groups.reserve(groupIds.size());
            for (auto it = groupIds.cbegin(); it != groupIds.cend(); ++it) {
                if (const MentionGroup* group = groupService.groupById(teamId, it.value())) {
                    const bool matches = query.isEmpty()
                        || group->name.startsWith(query, Qt::CaseInsensitive)
                        || group->displayName.startsWith(query, Qt::CaseInsensitive);
                    if (matches) {
                        groups.push_back(group);
                    }
                }
            }
            std::sort(groups.begin(), groups.end(),
                      [](const MentionGroup* lhs, const MentionGroup* rhs) {
                return QString::localeAwareCompare(lhs->name, rhs->name) < 0;
            });
            if (groups.size() > MentionSearchLimit) {
                groups.resize(MentionSearchLimit);
            }
            for (const MentionGroup* group : groups) {
                if (!group || group->name.isEmpty()) {
                    continue;
                }
                Candidate candidate;
                candidate.displayText = QStringLiteral("@") + group->name;
                candidate.insertText = group->name;
                candidate.detailText = group->displayName;
                if (group->memberCount > 0) {
                    const QString countText = tr("%n member(s)", nullptr, group->memberCount);
                    candidate.detailText = candidate.detailText.isEmpty()
                        ? countText : candidate.detailText + QStringLiteral(" · ") + countText;
                }
                candidate.filterKeys.push_back(group->displayName);
                appendCandidate(std::move(candidate));
            }
        }

        if (mentionSearchGuard) {
            for (const MentionGroup& group : mentionSearchGuard->remoteGroups) {
                if (group.name.isEmpty()) {
                    continue;
                }
                Candidate candidate;
                candidate.displayText = QStringLiteral("@") + group.name;
                candidate.insertText = group.name;
                candidate.detailText = group.displayName;
                if (group.memberCount > 0) {
                    const QString countText = tr("%n member(s)", nullptr, group.memberCount);
                    candidate.detailText = candidate.detailText.isEmpty()
                        ? countText : candidate.detailText + QStringLiteral(" · ") + countText;
                }
                candidate.filterKeys.push_back(group.displayName);
                appendCandidate(std::move(candidate));
            }
        }

        const auto appendUser = [&appendCandidate](const BackendUser* user) {
            if (!user || user->username.isEmpty()) {
                return;
            }

            Candidate candidate;
            candidate.displayText = user->getDisplayName();
            if (candidate.displayText.isEmpty()) {
                candidate.displayText = user->username;
            }
            candidate.insertText = user->username;
            candidate.detailText = QStringLiteral("@") + user->username;
            candidate.filterKeys.push_back(user->username);
            if (!user->nickname.isEmpty()) {
                candidate.filterKeys.push_back(user->nickname);
            }
            if (!user->first_name.isEmpty()) {
                candidate.filterKeys.push_back(user->first_name);
            }
            if (!user->last_name.isEmpty()) {
                candidate.filterKeys.push_back(user->last_name);
            }
            if (!user->email.isEmpty()) {
                candidate.filterKeys.push_back(user->email);
            }
            appendCandidate(std::move(candidate));
        };

        const auto appendRemoteUser =
            [&appendCandidate](const UserAutocompleteProfile& user) {
            if (user.username.isEmpty()) {
                return;
            }

            Candidate candidate;
            candidate.displayText = user.displayName();
            if (candidate.displayText.isEmpty()) {
                candidate.displayText = user.username;
            }
            candidate.insertText = user.username;
            candidate.detailText = QStringLiteral("@") + user.username;
            candidate.filterKeys.push_back(user.username);
            if (!user.nickname.isEmpty()) {
                candidate.filterKeys.push_back(user.nickname);
            }
            if (!user.firstName.isEmpty()) {
                candidate.filterKeys.push_back(user.firstName);
            }
            if (!user.lastName.isEmpty()) {
                candidate.filterKeys.push_back(user.lastName);
            }
            appendCandidate(std::move(candidate));
        };

        // Match the official client: synchronous work is deliberately bounded
        // to a small local channel-member set. Never walk/sort Storage::allUsers
        // from the keystroke path; remote discovery belongs to /users/autocomplete.
        const QVector<const BackendUser*> channelUsers =
            localMentionUsers(channel, query, MentionSearchLimit);
        for (const BackendUser* user : channelUsers) {
            appendUser(user);
        }

        // Preserve the server's relevance order. The endpoint returns channel
        // members first and a separate out-of-channel list, each bounded by the
        // requested limit.
        if (mentionSearchGuard) {
            for (const UserAutocompleteProfile& user
                 : mentionSearchGuard->remoteInChannel) {
                appendRemoteUser(user);
            }
            for (const UserAutocompleteProfile& user
                 : mentionSearchGuard->remoteOutOfChannel) {
                appendRemoteUser(user);
            }
        }

        return candidates;
    };

    auto* channelSearch = new ChannelReferenceSearchState(ui->outgoingPostCreator);
    QPointer<ChannelReferenceSearchState> channelSearchGuard(channelSearch);
    QPointer<OutgoingPostCreator> channelEditorGuard(ui->outgoingPostCreator);
    InteractiveTextEdit::CompletionRule channelRule;
    channelRule.prefix = QStringLiteral("~");
    channelRule.queryChanged =
        [this, channelSearchGuard, channelEditorGuard](const QString& query) {
        if (!channelSearchGuard || !channelEditorGuard) {
            return;
        }

        ++channelSearchGuard->generation;
        channelSearchGuard->query = query;
        channelSearchGuard->remoteChannels.clear();

        // Bare '~' can be answered immediately from the joined channels. Once
        // the user types a prefix, also search the server-side public directory
        // so unjoined public channels can be referenced without opening Browse
        // Channels first.
        if (query.isEmpty()) {
            return;
        }

        const QString teamId = teamContextId();
        if (teamId.isEmpty()) {
            return;
        }

        const quint64 generation = channelSearchGuard->generation;
        const QPointer<Backend> requestSession(session());
        if (!requestSession) return;
        const QPointer<ChatArea> areaGuard(this);
        requestSession->searchTeamPublicChannels(
            teamId, query,
            [areaGuard, requestSession, channelSearchGuard, channelEditorGuard,
             query, generation](QJsonArray channels) {
                if (!areaGuard || !requestSession || areaGuard->session() != requestSession.data()
                    || !channelSearchGuard || !channelEditorGuard
                    || generation != channelSearchGuard->generation
                    || query != channelSearchGuard->query) {
                    return;
                }

                QVector<ChannelReferenceResult> results;
                results.reserve(channels.size());
                for (const auto& value : channels) {
                    const QJsonObject object = value.toObject();
                    const QString name = object.value(QStringLiteral("name")).toString();
                    if (name.isEmpty()) {
                        continue;
                    }
                    ChannelReferenceResult result;
                    result.name = name;
                    result.displayName = object.value(
                        QStringLiteral("display_name")).toString();
                    result.purpose = object.value(
                        QStringLiteral("purpose")).toString();
                    results.push_back(std::move(result));
                    if (results.size() >= ChannelReferenceSearchLimit) {
                        break;
                    }
                }
                channelSearchGuard->remoteChannels = std::move(results);
                channelEditorGuard->refreshCompletions();
            });
    };
    channelRule.provider = [this, channelSearchGuard] {
        using Candidate = InteractiveTextEdit::CompletionCandidate;
        QVector<Candidate> candidates;
        QSet<QString> seen;
        const QString query = channelSearchGuard
            ? channelSearchGuard->query : QString();

        const auto appendCandidate = [&candidates, &seen](
                                         const QString& name,
                                         const QString& displayName,
                                         const QString& purpose) {
            const QString key = name.toCaseFolded();
            if (key.isEmpty() || seen.contains(key)) {
                return;
            }
            seen.insert(key);

            Candidate candidate;
            candidate.displayText = displayName.isEmpty()
                ? QStringLiteral("~") + name : displayName;
            candidate.insertText = name;
            candidate.detailText = QStringLiteral("~") + name;
            candidate.filterKeys.push_back(name);
            if (!displayName.isEmpty()) {
                candidate.filterKeys.push_back(displayName);
            }
            if (!purpose.isEmpty()) {
                candidate.filterKeys.push_back(purpose);
            }
            candidates.push_back(std::move(candidate));
        };

        const QString teamId = teamContextId();
        const BackendTeam* team = channel.team;
        if (!team && !teamId.isEmpty()) {
            team = channel.storage.getTeamById(teamId);
        }

        if (team) {
            QVector<const BackendChannel*> localChannels;
            localChannels.reserve(static_cast<int>(team->channels.size()));
            for (const auto& localChannel : team->channels) {
                if (!localChannel || localChannel->name.isEmpty()) {
                    continue;
                }
                const bool matches = query.isEmpty()
                    || localChannel->name.contains(query, Qt::CaseInsensitive)
                    || localChannel->display_name.contains(query, Qt::CaseInsensitive)
                    || localChannel->purpose.contains(query, Qt::CaseInsensitive);
                if (matches) {
                    localChannels.push_back(localChannel.get());
                }
            }
            std::sort(localChannels.begin(), localChannels.end(),
                      [](const BackendChannel* lhs, const BackendChannel* rhs) {
                const QString lhsName = lhs->display_name.isEmpty()
                    ? lhs->name : lhs->display_name;
                const QString rhsName = rhs->display_name.isEmpty()
                    ? rhs->name : rhs->display_name;
                return QString::localeAwareCompare(lhsName, rhsName) < 0;
            });
            if (localChannels.size() > ChannelReferenceSearchLimit) {
                localChannels.resize(ChannelReferenceSearchLimit);
            }
            for (const BackendChannel* localChannel : localChannels) {
                appendCandidate(localChannel->name,
                                localChannel->display_name,
                                localChannel->purpose);
            }
        }

        if (channelSearchGuard) {
            for (const ChannelReferenceResult& remote
                 : channelSearchGuard->remoteChannels) {
                appendCandidate(remote.name, remote.displayName, remote.purpose);
            }
        }

        return candidates;
    };

    ui->outgoingPostCreator->setCompletionRules(
        {std::move(mentionRule), std::move(channelRule)});

    connect(&account_, &Account::sessionChanged, this,
        [mentionSearchGuard, channelSearchGuard, mentionEditorGuard](Backend*) {
            if (mentionSearchGuard) {
                ++mentionSearchGuard->generation;
                mentionSearchGuard->remoteInChannel.clear();
                mentionSearchGuard->remoteOutOfChannel.clear();
                mentionSearchGuard->remoteGroups.clear();
            }
            if (channelSearchGuard) {
                ++channelSearchGuard->generation;
                channelSearchGuard->remoteChannels.clear();
            }
            if (mentionEditorGuard) mentionEditorGuard->refreshCompletions();
        });

    // Install the context controller eagerly so it also observes edit mode,
    // which can be entered without first using quoted replies.
    QuotedReplyController::instance(*this);

    loadingDelayTimer = new QTimer(this);
    loadingDelayTimer->setSingleShot(true);
    loadingDelayTimer->setInterval(LoadingIndicatorDelayMs);
    connect(loadingDelayTimer, &QTimer::timeout, this, [this] {
        if (pendingMessageLoads > 0 && ui && ui->attachButton) {
            ui->attachButton->setProperty(ComposerMessageLoadingProperty, true);
        }
    });

    connect(ui->listWidget, &LongListWidget::rangeRequested, this,
            [this](int, int, LongListWidget::RequestReason, quint64) {
        beginMessageLoading();
    });
    connect(ui->listWidget, &LongListWidget::rangeRequestFinished, this,
            [this](int, int) {
        endMessageLoading();
    });
}

void ChatArea::focusComposer()
{
    if (ui && ui->outgoingPostCreator) {
        ui->outgoingPostCreator->setFocus(Qt::OtherFocusReason);
    }
}

void ChatArea::beginMessageLoading()
{
    ++pendingMessageLoads;
    if (pendingMessageLoads == 1 && loadingDelayTimer
        && ui && ui->attachButton
        && !ui->attachButton->property(ComposerMessageLoadingProperty).toBool()) {
        loadingDelayTimer->start();
    }
}

void ChatArea::endMessageLoading()
{
    if (pendingMessageLoads <= 0) {
        return;
    }

    --pendingMessageLoads;
    if (pendingMessageLoads != 0) {
        return;
    }

    if (loadingDelayTimer) {
        loadingDelayTimer->stop();
    }
    if (ui && ui->attachButton) {
        ui->attachButton->setProperty(ComposerMessageLoadingProperty, false);
    }
}

void ChatArea::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (!event) {
        return;
    }

    // Detached threads are independent top-level windows. The main-window
    // activation handler intentionally does not inspect them.
    if (event->type() == QEvent::ActivationChange
        && isWindow() && isActiveWindow()) {
        onMainWindowActivate();
    }

    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::ApplicationPaletteChange
        || event->type() == QEvent::StyleChange) {
        if (ui) {
            ui->addEmojiButton->update();
            ui->attachButton->update();
            ui->sendButton->update();
            if (QMenu* menu = ui->attachButton->menu()) {
                IconUtils::refreshMenuActionIcons(*menu);
            }
            refreshHeaderActionIcons();
        }
    }
}

void ChatArea::bindComposerSession(QObject& context)
{
    auto* transport = session();
    if (!transport) return;
    auto& ktalk = KTalkIntegration::instance(*transport);
    if (composerKTalkAction_) {
        composerKTalkAction_->setIcon(ktalk.icon());
        composerKTalkAction_->setVisible(ktalk.isAvailable());
        connect(&ktalk, &KTalkIntegration::availabilityChanged, &context, [this](bool available) {
            composerKTalkAction_->setVisible(available);
        });
        connect(&ktalk, &KTalkIntegration::iconChanged, &context, [this, &ktalk] {
            composerKTalkAction_->setIcon(ktalk.icon());
        });
    }

    auto& groups = MentionGroupService::instance(*transport);
    const QPointer<OutgoingPostCreator> editor(ui->outgoingPostCreator);
    const QPointer<Backend> requestSession(transport);
    const QPointer<ChatArea> guard(this);
    connect(&groups, &MentionGroupService::groupsChanged, &context,
        [guard, requestSession, editor](const QString& changedTeamId) {
            if (!guard || !requestSession || guard->session() != requestSession.data()
                || changedTeamId != guard->teamContextId()) return;
            MentionGroupService::instance(*requestSession).ensureTeamGroups(changedTeamId,
                [guard, requestSession, editor] {
                    if (guard && requestSession && guard->session() == requestSession.data() && editor)
                        editor->refreshCompletions();
                });
        });
    const QString teamId = teamContextId();
    if (!teamId.isEmpty()) groups.ensureTeamGroups(teamId);
    if (editor) editor->refreshCompletions();
}

} // namespace Mattermost
