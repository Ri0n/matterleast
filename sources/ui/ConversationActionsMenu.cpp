#include <QTextDocument>
#include <QInputDialog>
#include <QLineEdit>
#include "backend/types/BackendPost.h"
#include "backend/ConversationAliasService.h"
#include "channel-tree/FollowingPresentation.h"
#include "ui/ContextMenus.h"
#include "ConversationActionsMenu.h"
#include "NotificationExceptions.h"
#include <QActionGroup>

#include <functional>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QActionGroup>
#include <QMessageBox>
#include <QPointer>

#include "backend/Backend.h"
#include "backend/Account.h"
#include "application/ThreadFollowModel.h"
#include "backend/FollowingModel.h"
#include "backend/ThreadFollowService.h"
#include "backend/ConversationsManager.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "channel-tree/SidebarChannelMovePolicy.h"
#include "channel-tree-dialogs/EditChannelPropertiesDialog.h"
#include "backend/ChannelNamePolicy.h"
#include "channel-tree-dialogs/UserSearchDialog.h"
#include "channel-tree-dialogs/ViewChannelMembersListDialog.h"
#include "chat-area/ChannelTopicEditDialog.h"
#include "info-dialogs/ChannelInfoDialog.h"
#include "info-dialogs/UserProfileDialog.h"
#include "mainwindow.h"
#include "navigation/AppNavigationService.h"
#include "navigation/ConversationReference.h"
#include "ui/IconUtils.h"

namespace Mattermost {
namespace {

BackendChannel* getChannel(Backend& backend, const QString& id)
{
    return backend.getStorage().getChannelById(id);
}

QString menuTeamId(const BackendChannel& channel, const QString& preferredTeamId)
{
    if (channel.team)
        return channel.team->id;
    return channel.storage.getTeamById(preferredTeamId) ? preferredTeamId : QString();
}

QString sourceCategoryId(const SidebarTeamState& state, const QString& channelId)
{
    for (const QString& id : state.order) {
        const SidebarCategory* category = state.category(id);
        if (category && category->channelIds.contains(channelId)) {
            return id;
        }
    }
    return {};
}

void warnIfFailed(QPointer<QWidget> parent, const QString& title,
                  const QString& message, bool success)
{
    if (!success && parent) {
        QMessageBox::warning(parent, title, message);
    }
}

QAction* addAction(QMenu& menu, const QString& name, const QString& title,
                   const QString& iconPath, std::function<void()> handler)
{
    QAction* action = menu.addAction(title);
    action->setObjectName(name);
    if (!iconPath.isEmpty()) {
        IconUtils::setMenuActionIcon(*action, iconPath);
    }
    if (handler) {
        QObject::connect(action, &QAction::triggered, &menu,
                         [handler = std::move(handler)] { handler(); });
    }
    return action;
}

void openGroupConversionDialog(Account& account, Backend& backend, const QString& channelId,
                               const QString& preferredTeam, QWidget* parent)
{
    if (!parent) return;
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("convertGroupMessageDialog"));
    dialog->setWindowTitle(QObject::tr("Convert to private channel"));
    auto* layout = new QVBoxLayout(dialog);
    auto* explanation = new QLabel(QObject::tr(
        "The group message will become a private channel in the selected team. "
        "Its message history and members are retained. This cannot be undone."), dialog);
    explanation->setWordWrap(true);
    layout->addWidget(explanation);
    auto* form = new QFormLayout;
    auto* teams = new QComboBox(dialog);
    teams->setObjectName(QStringLiteral("conversionTeam"));
    auto* displayName = new QLineEdit(dialog);
    displayName->setObjectName(QStringLiteral("conversionDisplayName"));
    displayName->setMaxLength(64);
    auto* urlName = new QLineEdit(dialog);
    urlName->setObjectName(QStringLiteral("conversionUrlName"));
    urlName->setMaxLength(64);
    form->addRow(QObject::tr("Team:"), teams);
    form->addRow(QObject::tr("Display name:"), displayName);
    form->addRow(QObject::tr("URL name:"), urlName);
    layout->addLayout(form);
    auto* status = new QLabel(QObject::tr("Loading common teams…"), dialog);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    auto* convert = buttons->button(QDialogButtonBox::Ok);
    convert->setText(QObject::tr("Convert"));
    convert->setEnabled(false);
    layout->addWidget(buttons);
    const QPointer<QDialog> dialogGuard(dialog);
    const QPointer<Backend> backendGuard(&backend);
    const QPointer<Account> owner(&account);
    const auto validate = [teams, displayName, urlName, convert] {
        convert->setEnabled(teams->currentIndex() >= 0 && teams->isEnabled()
            && validChannelDisplayName(displayName->text())
            && validChannelUrlName(urlName->text().trimmed()));
    };
    teams->setEnabled(false);
    QObject::connect(displayName, &QLineEdit::textChanged, dialog, [urlName, validate](const QString& text) {
        if (!urlName->isModified())
            urlName->setText(generatedChannelName(text));
        validate();
    });
    QObject::connect(urlName, &QLineEdit::textChanged, dialog, validate);
    QObject::connect(teams, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog, validate);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog,
        [dialogGuard, backendGuard, owner, channelId, teams, displayName, urlName, status, validate] {
        if (!dialogGuard || !backendGuard || !teams->isEnabled()) return;
        const QString teamId = teams->currentData().toString();
        const QString name = urlName->text().trimmed();
        const QString display = displayName->text().trimmed();
        teams->setEnabled(false);
        displayName->setEnabled(false);
        urlName->setEnabled(false);
        validate();
        status->setText(QObject::tr("Converting…"));
        backendGuard->convertGroupMessageToChannel(channelId, teamId, name, display,
            [dialogGuard, backendGuard, owner, channelId, teams, displayName, urlName, status, validate]
            (bool success, const QString& error) {
            if (!dialogGuard || !backendGuard) return;
            if (success) {
                dialogGuard->accept();
                if (owner && owner->backend() == backendGuard.data())
                    owner->navigation().openChannel(channelId);
                return;
            }
            status->setText(error);
            teams->setEnabled(true);
            displayName->setEnabled(true);
            urlName->setEnabled(true);
            validate();
        });
    });
    dialog->open();
    backend.retrieveGroupConversionTeams(channelId,
        [dialogGuard, backendGuard, preferredTeam, teams, status, validate]
        (const QJsonArray& commonTeams, const QString& error) {
        if (!dialogGuard || !backendGuard) return;
        if (!error.isEmpty()) {
            status->setText(error);
            return;
        }
        for (const auto& value : commonTeams) {
            const QString id = value.toObject().value(QStringLiteral("id")).toString();
            const BackendTeam* team = backendGuard->getStorage().getTeamById(id);
            if (team && teams->findData(id) < 0)
                teams->addItem(team->display_name.isEmpty() ? team->name : team->display_name, id);
        }
        if (!teams->count()) {
            status->setText(QObject::tr("There is no common team for all group members."));
            return;
        }
        const int preferred = teams->findData(preferredTeam);
        if (preferred >= 0) teams->setCurrentIndex(preferred);
        teams->setEnabled(true);
        status->clear();
        validate();
    });
}

} // namespace

void ConversationActionsMenu::addNotifications(QMenu& menu, Account& account,
                                                const QString& id, const QString& categoryTeam)
{
    auto* action = menu.addAction(QObject::tr("Notifications"));
    action->setObjectName(QStringLiteral("toggleConversationMuteAction"));
    IconUtils::setMenuActionIcon(*action, QStringLiteral(":/icons/bell"));
    auto* submenu = new QMenu(&menu);
    const bool category = !categoryTeam.isEmpty();
    const auto resolve = [owner = QPointer<Account>(&account),
                          session = QPointer<Backend>(account.backend()), id, categoryTeam, category] {
        if (!owner || !session || owner->backend() != session.data())
            return static_cast<ConversationsManager*>(nullptr);
        auto& service = owner->conversations();
        if (!category) return getChannel(*session, id) ? &service : nullptr;
        auto* state = service.teamState(categoryTeam);
        return state && state->category(id) ? &service : nullptr;
    };
    using Mode = NotificationExceptions::Mode;
    auto* choices = new QActionGroup(submenu);
    for (int i = 0; i <= int(Mode::Off); ++i) {
        const auto mode = Mode(i);
        auto* choice = submenu->addAction(NotificationExceptions::modeLabel(mode));
        choice->setObjectName(QStringLiteral("notificationMode%1").arg(i));
        choice->setCheckable(true);
        choices->addAction(choice);
        QObject::connect(choice, &QAction::triggered, choice, [=] {
            if (auto* service = resolve()) {
                auto rule = service->notificationRule(id, category);
                rule.mode = mode;
                service->setNotificationRule(id, category, rule);
            }
        });
    }
    const auto refreshMode = [=] {
        auto* service = resolve();
        choices->setEnabled(service != nullptr);
        if (service)
            choices->actions().at(int(service->notificationRule(id, category).mode))->setChecked(true);
    };
    QObject::connect(submenu, &QMenu::aboutToShow, choices, refreshMode);
    submenu->addSeparator();
    auto* mute = submenu->addAction(QObject::tr("Mute"));
    const auto refresh = [=] {
        auto* service = resolve();
        action->setEnabled(service != nullptr);
        if (!service) return;
        const auto rule = service->notificationRule(id, category);
        const bool muted = rule.paused() || (category
            ? service->teamState(categoryTeam)->category(id)->muted
            : service->individuallyMuted(id));
        const bool inherited = !category && !muted && service->effectiveNotifications(id).paused();
        action->setMenu(muted || inherited ? nullptr : submenu);
        action->setEnabled(!inherited);
        action->setText(inherited ? QObject::tr("Muted by category")
                        : muted ? QObject::tr("Enable notifications") : QObject::tr("Notifications"));
        refreshMode();
    };
    QObject::connect(&menu, &QMenu::aboutToShow, action, refresh);
    refresh();
    const auto changeMute = [=, session = QPointer<Backend>(account.backend()),
                             parent = QPointer<QWidget>(menu.parentWidget())](bool enabled) {
        auto* service = resolve();
        if (!service || !session) return;
        auto rule = service->notificationRule(id, category);
        rule.until = 0;
        if (category) {
            auto value = *service->teamState(categoryTeam)->category(id);
            if (!value.supportsMute()) {
                rule.until = enabled ? -1 : 0;
            } else if (value.muted != enabled) {
                value.muted = enabled;
                service->updateCategory(value, {}, [parent] {
                    warnIfFailed(parent, QObject::tr("Category update"),
                                 QObject::tr("Could not update this category."), false);
                });
            }
        } else if (service->individuallyMuted(id) != enabled) {
            service->setChannelMuted(*getChannel(*session, id), enabled);
        }
        if (service->notificationRule(id, category).until != rule.until)
            service->setNotificationRule(id, category, rule);
    };
    QObject::connect(action, &QAction::triggered, action, [changeMute] { changeMute(false); });
    QObject::connect(mute, &QAction::triggered, mute, [changeMute] { changeMute(true); });
    const auto pause = [=](const QString& label, int minutes) {
        auto* item = submenu->addAction(label);
        QObject::connect(item, &QAction::triggered, item, [=] {
            if (auto* service = resolve()) {
                auto rule = service->notificationRule(id, category);
                rule.until = QDateTime::currentMSecsSinceEpoch() + minutes * 60000;
                service->setNotificationRule(id, category, rule);
            }
        });
    };
    pause(QObject::tr("Mute for 10 minutes"), 10);
    pause(QObject::tr("Mute for 1 hour"), 60);
    pause(QObject::tr("Mute for 6 hours"), 360);
}

void ConversationActionsMenu::exec(QWidget* parent, const QPoint& position, Account& account,
                                   const QString& channelId, const QString& teamId, const QString& rootId)
{
    if (!account.backend() || !account.storage()->getChannelById(channelId)) return;
    QMenu menu(parent);
    menu.setObjectName(QStringLiteral("conversationActionsMenu"));
    populate(menu, account, channelId, teamId, parent, rootId);
    menu.exec(position);
}

void ConversationActionsMenu::populate(
    QMenu& menu, Account& account, const QString& channelId,
    const QString& teamId, QWidget* dialogParent, const QString& rootId)
{
    const bool thread = !rootId.isEmpty();
    auto* session = account.backend();
    if (!session) return;
    Backend& backend = *session;
    const QPointer<Account> owner(&account);
    // The caller owns the menu. Never capture a sidebar row or ChatArea:
    // reconciliation or tab changes can destroy them while a menu is open.
    const QPointer<Backend> backendPtr(&backend);
    const QPointer<QWidget> parentGuard(dialogParent);
    const auto activeChannel = [owner, backendPtr, channelId] {
        return owner && backendPtr && owner->backend() == backendPtr.data()
            ? getChannel(*backendPtr, channelId) : nullptr;
    };
    auto& aliases = account.aliases();
    auto* aliasAction = addAction(menu, QStringLiteral("conversationAlias"), QString(),
                                  QStringLiteral(":/icons/edit"), {});
    auto* aliasesEnabled = MLOptions::instance()->optionObject(Aliases::enabled, true);
    aliasAction->setVisible(aliasesEnabled->value().toBool());
    QObject::connect(aliasesEnabled, &MLOptionObject::changed, aliasAction,
        [aliasAction, &menu](const QVariant& enabled) {
            // Restore any temporary menu customization before changing availability.
            if (!enabled.toBool() && menu.isVisible()) menu.close();
            aliasAction->setVisible(enabled.toBool());
        });
    const auto refreshAlias = [aliasAction, owner, channelId, rootId] {
        if (!owner) return;
        aliasAction->setText(owner->aliases().exact(channelId, rootId).isEmpty()
            ? QObject::tr("Add alias…") : QObject::tr("Edit alias…"));
    };
    refreshAlias();
    QObject::connect(&aliases, &ConversationAliasService::changed, aliasAction,
        [refreshAlias, channelId, rootId](const QString& channel, const QString& root) {
            if (channelId == channel && rootId == root) refreshAlias();
        });
    QObject::connect(&Aliases::Store::instance(), &Aliases::Store::reset, aliasAction, refreshAlias);
    QObject::connect(aliasAction, &QAction::triggered, &menu,
        [activeChannel, parentGuard, owner, channelId, rootId, aliasesEnabled] {
            if (!aliasesEnabled->value().toBool()) return;
            auto* channel = activeChannel();
            if (!channel || !parentGuard) return;
            const auto* root = channel->postIdToPost.value(rootId);
            auto* dialog = new QInputDialog(parentGuard);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            const auto name = owner->aliases().exact(channelId, rootId);
            if (rootId.isEmpty())
                dialog->setWindowTitle(name.isEmpty() ? QObject::tr("Add conversation alias") : QObject::tr("Edit conversation alias"));
            else
                dialog->setWindowTitle(name.isEmpty() ? QObject::tr("Add thread alias") : QObject::tr("Edit thread alias"));
            QString target = root && !root->isDeleted ? followingMessageToolTip(root->message) : QString();
            if (target.isEmpty()) target = owner->aliases().originalName(*channel);
            QString prompt = target + QStringLiteral("\n\n") + QObject::tr("Only you see this alias on this device.");
            if (!name.isEmpty())
                prompt += QLatin1Char('\n') + QObject::tr("Clear the field and select OK to remove the alias.");
            dialog->setLabelText(Qt::convertFromPlainText(prompt, Qt::WhiteSpaceNormal));
            dialog->setTextValue(name);
            if (auto* input = dialog->findChild<QLineEdit*>()) input->setClearButtonEnabled(true);
            QObject::connect(dialog, &QDialog::accepted, dialog, [dialog, owner, channelId, rootId, activeChannel] {
                if (activeChannel()) owner->aliases().save(channelId, rootId, dialog->textValue());
            });
            dialog->open();
        });
    if (thread) {
        // History pages can contain followed roots outside the recent membership cache.
        const auto followedTeam = [activeChannel, owner, backendPtr, channelId, teamId, rootId]() -> QString {
            const auto* channel = activeChannel();
            if (!channel || backendPtr->networkSession().retired()) return {};
            const auto& model = owner->following();
            const auto history = model.treeHistory().constFind(rootId);
            const auto older = model.olderThreads().constFind(rootId);
            QString context = teamId;
            const bool inTree = history != model.treeHistory().cend() && history->channelId == channelId;
            const bool inActivity = older != model.olderThreads().cend() && older->channelId == channelId;
            if (!ThreadFollowService::instance(*backendPtr).cachedFollowing(rootId).value_or(inTree || inActivity))
                return {};
            if (inTree && !history->teamId.isEmpty()) context = history->teamId;
            else if (inActivity && !older->teamId.isEmpty()) context = older->teamId;
            return ThreadFollowModel::teamFor(*owner, *channel, rootId, context);
        };
        if (!followedTeam().isEmpty()) {
            auto& service = ThreadFollowService::instance(backend);
            auto* action = addAction(menu, QStringLiteral("unfollowThread"), QObject::tr("Unfollow thread"),
                                    QStringLiteral(":/icons/bell"), {});
            const auto refresh = [action, followedTeam, backendPtr, rootId](const QString& root) {
                if (root == rootId)
                    action->setEnabled(!followedTeam().isEmpty()
                        && !ThreadFollowService::instance(*backendPtr).followUpdatePending(rootId));
            };
            refresh(rootId);
            QObject::connect(&service, &ThreadFollowService::followUpdateChanged, action, refresh);
            QObject::connect(&service, &ThreadFollowService::membershipResolved, action, refresh);
            QObject::connect(action, &QAction::triggered, &menu,
                [followedTeam, backendPtr, parentGuard, rootId, activeChannel] {
                    const auto team = followedTeam();
                    if (team.isEmpty()) return;
                    auto& commands = ThreadFollowService::instance(*backendPtr);
                    if (commands.followUpdatePending(rootId)) return;
                    commands.setFollowing(team, rootId, false, [parentGuard, activeChannel](bool ok) {
                        if (!ok && activeChannel())
                            warnIfFailed(parentGuard, QObject::tr("Unfollow thread"),
                                         QObject::tr("Could not unfollow this thread."), false);
                    });
                });
        }
    } else {
        auto* modes = menu.addMenu(QObject::tr("Thread display mode"));
        modes->menuAction()->setObjectName(QStringLiteral("threadMode"));
        auto* group = new QActionGroup(modes);
        const QStringList labels{QObject::tr("Classic"), QObject::tr("Inline threads"),
                                 QObject::tr("Latest response")};
        for (int i = -1; i < labels.size(); ++i) {
            auto* action = modes->addAction(QString());
            group->addAction(action);
            action->setCheckable(true);
            action->setObjectName(QStringLiteral("threadMode%1").arg(i));
            const auto refresh = [owner, action, channelId, labels, i](const QString& id) {
                if (!owner || (!id.isEmpty() && id != channelId)) return;
                action->setText(i < 0 ? QObject::tr("Use default (%1)").arg(
                    labels.at(int(owner->defaultThreadMode(channelId)))) : labels.at(i));
                action->setChecked(owner->threadOverride(channelId) == ThreadDisplayMode(i));
            };
            refresh({});
            QObject::connect(&account, &Account::threadModeChanged, action, refresh);
            QObject::connect(action, &QAction::triggered, &account, [owner, channelId, activeChannel, i] {
                if (activeChannel()) owner->setThreadMode(channelId, ThreadDisplayMode(i));
            });
        }
    }
    const auto conversationModel = [owner, backendPtr]() -> ConversationsManager* {
        return owner && backendPtr && owner->backend() == backendPtr.data()
            ? &owner->conversations() : nullptr;
    };
    const auto resolveTeam = [activeChannel, teamId] {
        const BackendChannel* channel = activeChannel();
        return channel ? menuTeamId(*channel, teamId) : QString();
    };
    QObject::connect(&menu, &QMenu::aboutToShow, &menu,
                     [&menu] { IconUtils::refreshMenuActionIcons(menu); });

    if (!thread) {
        addAction(menu, QStringLiteral("openConversationInTabAction"),
                  QObject::tr("Open in new tab"), QStringLiteral(":/icons/open-in-new-tab"),
                  [owner, channelId] {
            if (owner) owner->navigation().openChannelInTab(channelId);
        });
    }

    if (!thread) {
        addAction(menu, QStringLiteral("searchConversationAction"),
                  QObject::tr("Search in conversation"), QStringLiteral(":/icons/search"),
                  [backendPtr, channelId] {
            // Both the header and the sidebar route through the same search page.
            if (!backendPtr) return;
            for (QWidget* widget : QApplication::topLevelWidgets()) {
                auto* window = qobject_cast<MainWindow*>(widget);
                if (window && window->admitsNavigationBackend(*backendPtr)) {
                    window->openMessageSearchForBackend(*backendPtr, channelId);
                    break;
                }
            }
        });
    }

    QAction* copyReference = addAction(
        menu, QStringLiteral("copyConversationReferenceAction"),
        QObject::tr("Copy reference"), QStringLiteral(":/icons/copy"),
        [backendPtr, activeChannel] {
        if (const BackendChannel* channel = activeChannel()) {
            const QString reference = ConversationReference::copyText(*backendPtr, *channel);
            if (!reference.isEmpty()) {
                QApplication::clipboard()->setText(reference);
            }
        }
    });
    const auto destinationLink = [backendPtr, activeChannel, resolveTeam, rootId] {
        const auto* channel = activeChannel();
        return channel ? ConversationReference::destinationWebUrl(
            *backendPtr, *channel, resolveTeam(), rootId) : QString();
    };
    QAction* copyLink = addAction(
        menu, QStringLiteral("copyConversationLinkAction"),
        thread ? QObject::tr("Copy link to thread") : QObject::tr("Copy link to chat"),
        QStringLiteral(":/icons/link"), [destinationLink] {
        const QString link = destinationLink();
        if (!link.isEmpty())
            QApplication::clipboard()->setText(link);
    });
    QObject::connect(&menu, &QMenu::aboutToShow, &menu,
                     [copyReference, copyLink, activeChannel, backendPtr, destinationLink] {
        const BackendChannel* channel = activeChannel();
        const QString reference = channel
            ? ConversationReference::copyText(*backendPtr, *channel) : QString();
        copyReference->setVisible(!reference.isEmpty());
        copyLink->setEnabled(!destinationLink().isEmpty());
    });

    if (thread) {
        return; // Thread-only AI / follow actions are owned by ChatArea.
    }

    menu.addSeparator();

    QAction* favorite = addAction(
        menu, QStringLiteral("toggleConversationFavoriteAction"),
        QObject::tr("Add to Favorites"), QStringLiteral(":/icons/heart-outline"),
        [conversationModel, activeChannel, channelId, resolveTeam, parentGuard] {
        auto* model = conversationModel();
        if (!model) return;
        BackendChannel* channel = activeChannel();
        if (!channel) {
            return;
        }
        const QString currentTeam = resolveTeam();
        auto& sidebar = *model;
        const bool next = !sidebar.isChannelFavorite(*channel, currentTeam);
        sidebar.setChannelFavorite(currentTeam, channelId, next,
            [parentGuard](bool ok) {
            warnIfFailed(parentGuard, QObject::tr("Favorites"),
                         QObject::tr("Could not update Favorites."), ok);
        });
    });

    addNotifications(menu, account, channelId);
    QObject::connect(&menu, &QMenu::aboutToShow, &menu,
                     [favorite, activeChannel, resolveTeam, conversationModel] {
        const BackendChannel* channel = activeChannel();
        auto* model = conversationModel();
        if (!channel || !model) {
            favorite->setEnabled(false);
            return;
        }
        auto& service = *model;
        const QString currentTeam = resolveTeam();
        const SidebarTeamState* state = service.teamState(currentTeam);
        const bool available = state
            && state->categoryByType(QStringLiteral("favorites"));
        const bool isFavorite = available
            && service.isChannelFavorite(*channel, currentTeam);
        favorite->setEnabled(available);
        favorite->setText(isFavorite ? QObject::tr("Remove from Favorites")
                                     : QObject::tr("Add to Favorites"));
        IconUtils::setMenuActionIcon(
            *favorite, isFavorite ? QStringLiteral(":/icons/heart-filled")
                                  : QStringLiteral(":/icons/heart-outline"));
    });

    QMenu* categories = menu.addMenu(QObject::tr("Move to category"));
    categories->setObjectName(QStringLiteral("moveConversationToCategoryMenu"));
    categories->menuAction()->setObjectName(
        QStringLiteral("moveConversationToCategoryMenu"));
    IconUtils::setMenuActionIcon(*categories->menuAction(),
                                 QStringLiteral(":/icons/menu-folder"));
    QObject::connect(categories, &QMenu::aboutToShow, categories,
                     [categories, conversationModel, channelId, resolveTeam, parentGuard] {
        categories->clear();
        auto* model = conversationModel();
        if (!model) return;
        auto& sidebar = *model;
        const QString currentTeam = resolveTeam();
        const SidebarTeamState* state = sidebar.teamState(currentTeam);
        if (state) {
            const QString sourceId = sourceCategoryId(*state, channelId);
            for (const QString& id : state->order) {
                const SidebarCategory* target = state->category(id);
                if (!target || !sidebarCategoryIsMoveTarget(
                        target->type, target->id, sourceId)) {
                    continue;
                }
                const QString label = !target->displayName.isEmpty()
                    ? target->displayName
                    : target->type == QLatin1String("favorites")
                        ? QObject::tr("Favorites") : QObject::tr("Category");
                QAction* action = categories->addAction(label);
                IconUtils::setMenuActionIcon(
                    *action, target->type == QLatin1String("favorites")
                        ? QStringLiteral(":/icons/heart-outline")
                        : QStringLiteral(":/icons/menu-folder"));
                QObject::connect(action, &QAction::triggered, categories,
                                 [conversationModel, currentTeam, channelId,
                                  destinationId = id, parentGuard] {
                    auto* model = conversationModel();
                    if (!model) return;
                    auto& service = *model;
                    if (const SidebarTeamState* snapshot =
                            service.teamState(currentTeam)) {
                        if (const SidebarCategory* destination =
                                snapshot->category(destinationId)) {
                            if (destination->type == QLatin1String("favorites")) {
                                service.setChannelFavorite(
                                    currentTeam, channelId, true,
                                    [parentGuard](bool ok) {
                                    warnIfFailed(parentGuard, QObject::tr("Favorites"),
                                                 QObject::tr("Could not update Favorites."), ok);
                                });
                                return;
                            }
                        }
                    }
                    service.moveChannelToCategory(
                        currentTeam, channelId, destinationId,
                        [parentGuard](bool ok) {
                        warnIfFailed(parentGuard, QObject::tr("Move to category"),
                                     QObject::tr("Could not move this conversation."), ok);
                    });
                });
            }
        }
        if (!categories->actions().isEmpty()) {
            categories->addSeparator();
        }
        QAction* create = categories->addAction(QObject::tr("Create new category…"));
        IconUtils::setMenuActionIcon(*create, QStringLiteral(":/icons/add"));
        create->setEnabled(state != nullptr);
        QObject::connect(create, &QAction::triggered, categories,
                         [conversationModel, channelId, currentTeam, parentGuard] {
            bool accepted = false;
            const QString name = QInputDialog::getText(
                parentGuard, QObject::tr("Create category"),
                QObject::tr("Category name:"), QLineEdit::Normal,
                QString(), &accepted).trimmed();
            auto* model = conversationModel();
            if (!model || !accepted || name.isEmpty()) {
                return;
            }
            auto& service = *model;
            const SidebarTeamState* currentState = service.teamState(currentTeam);
            const QString sourceId = currentState
                ? sourceCategoryId(*currentState, channelId) : QString();
            service.createCategory(
                currentTeam, name,
                [conversationModel, channelId, currentTeam, parentGuard](
                    const SidebarCategory& newCategory) {
                auto* model = conversationModel();
                if (!model) return;
                model->moveChannelToCategory(
                    currentTeam, channelId, newCategory.id,
                    [parentGuard](bool ok) {
                    warnIfFailed(parentGuard, QObject::tr("Move to category"),
                                 QObject::tr("Could not move this conversation."), ok);
                });
            }, sourceId, [parentGuard] {
                warnIfFailed(parentGuard, QObject::tr("Create category"),
                             QObject::tr("Could not create this category."), false);
            });
        });
    });

    QAction* removeCategory = addAction(
        menu, QStringLiteral("removeConversationFromCategoryAction"),
        QObject::tr("Remove from category"), QStringLiteral(":/icons/menu-folder"),
        [conversationModel, channelId, resolveTeam, parentGuard] {
        auto* model = conversationModel();
        if (!model) return;
        model->removeChannelFromCustomCategory(
            resolveTeam(), channelId, [parentGuard](bool ok) {
            warnIfFailed(parentGuard, QObject::tr("Remove from category"),
                         QObject::tr("Could not remove this conversation."), ok);
        });
    });
    QObject::connect(&menu, &QMenu::aboutToShow, &menu,
                     [removeCategory, categories, conversationModel, channelId, resolveTeam] {
        auto* model = conversationModel();
        const SidebarTeamState* state = model ? model->teamState(resolveTeam()) : nullptr;
        categories->menuAction()->setEnabled(state != nullptr);
        const SidebarCategory* source = state
            ? state->category(sourceCategoryId(*state, channelId)) : nullptr;
        removeCategory->setVisible(source && source->type == QLatin1String("custom"));
    });

    BackendChannel* original = activeChannel();
    const bool direct = original && original->type == BackendChannel::directChannel;
    const bool teamChannel = original
        && (original->type == BackendChannel::publicChannel
            || original->type == BackendChannel::privateChannel);

    if (direct) {
        menu.addSeparator();
        QAction* profile = addAction(
            menu, QStringLiteral("viewConversationProfileAction"),
            QObject::tr("View Profile"), QStringLiteral(":/icons/members"),
            [backendPtr, activeChannel, parentGuard, owner] {
            const BackendChannel* channel = activeChannel();
            BackendUser* peer = channel
                ? backendPtr->getStorage().getUserById(channel->name) : nullptr;
            if (peer && owner) {
                auto* dialog = new UserProfileDialog(*owner, *peer, parentGuard);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->show();
            }
        });
        QObject::connect(&menu, &QMenu::aboutToShow, &menu,
                         [profile, activeChannel, backendPtr] {
            const BackendChannel* channel = activeChannel();
            profile->setEnabled(channel
                && backendPtr->getStorage().getUserById(channel->name));
        });
    }

    const bool group = original && original->type == BackendChannel::groupChannel;
    if (group) {
        auto* separator = menu.addSeparator();
        auto* convert = addAction(menu, QStringLiteral("convertGroupMessageAction"),
            QObject::tr("Convert to private channel…"), QStringLiteral(":/icons/edit"),
            [backendPtr, activeChannel, resolveTeam, parentGuard, owner] {
            const BackendChannel* channel = activeChannel();
            if (owner && channel && channel->type == BackendChannel::groupChannel)
                openGroupConversionDialog(*owner, *backendPtr, channel->id, resolveTeam(), parentGuard);
        });
        const auto update = [activeChannel, separator, convert] {
            const auto* channel = activeChannel();
            const bool visible = channel && channel->type == BackendChannel::groupChannel;
            separator->setVisible(visible);
            convert->setVisible(visible);
        };
        QObject::connect(&menu, &QMenu::aboutToShow, &menu, update);
        update();
    }

    if (teamChannel || group) {
        const int firstTeamAction = menu.actions().size();
        menu.addSeparator();
        addAction(menu, QStringLiteral("viewChannelDetailsAction"),
                  QObject::tr("View channel details"), QStringLiteral(":/icons/menu-info"),
                  [activeChannel, parentGuard] {
            if (BackendChannel* channel = activeChannel()) {
                auto* dialog = new ChannelInfoDialog(*channel, parentGuard);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->show();
            }
        });
        addAction(menu, QStringLiteral("viewChannelMembersAction"),
                  QObject::tr("View channel members"), QStringLiteral(":/icons/members"),
                  [owner, backendPtr, activeChannel, parentGuard] {
            if (BackendChannel* channel = activeChannel(); owner && channel) {
                auto* dialog =
                    new ViewChannelMembersListDialog(*owner, *backendPtr, *channel, parentGuard);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->show();
            }
        });
        addAction(menu, QStringLiteral("addChannelMemberAction"),
                  QObject::tr("Add user to channel…"), QStringLiteral(":/icons/add"),
                  [backendPtr, activeChannel, parentGuard] {
            if (BackendChannel* channel = activeChannel()) {
                UserSearchDialog::showChannelMemberPicker(
                    *backendPtr, *channel, parentGuard);
            }
        });
        addAction(menu, QStringLiteral("editChannelTopicAction"),
                  QObject::tr("Edit channel topic…"), QStringLiteral(":/icons/edit"),
                  [backendPtr, activeChannel, parentGuard] {
            if (BackendChannel* channel = activeChannel()) {
                auto* dialog = new ChannelTopicEditDialog(
                    *backendPtr, *channel, parentGuard);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->open();
            }
        });
        addAction(menu, QStringLiteral("editChannelPropertiesAction"),
                  QObject::tr("Edit channel properties…"), QStringLiteral(":/icons/edit"),
                  [backendPtr, activeChannel, parentGuard] {
            if (BackendChannel* channel = activeChannel()) {
                auto* dialog = new EditChannelPropertiesDialog(*channel, parentGuard);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                const QPointer<BackendChannel> liveChannel(channel);
                QObject::connect(dialog, &QDialog::accepted, dialog,
                                 [backendPtr, liveChannel, dialog] {
                    if (backendPtr && liveChannel) {
                        backendPtr->editChannelProperties(
                            *liveChannel, dialog->getNewProperties());
                    }
                });
                dialog->open();
            }
        });
        menu.addSeparator();
        addAction(menu, QStringLiteral("leaveConversationAction"),
                  QObject::tr("Leave channel"), QStringLiteral(":/icons/menu-logout"),
                  [backendPtr, activeChannel, parentGuard] {
            const QPointer<BackendChannel> channel(activeChannel());
            if (channel && QMessageBox::question(
                    parentGuard, QObject::tr("Leave channel"),
                    QObject::tr("Leave the channel “%1”?")
                        .arg(channel->display_name)) == QMessageBox::Yes
                && channel && activeChannel() == channel.data()) {
                backendPtr->leaveChannel(*channel, [parentGuard, activeChannel, channel](
                    bool success, const QString& error) {
                    if (channel && activeChannel() == channel.data())
                        warnIfFailed(parentGuard, QObject::tr("Leave channel"), error, success);
                });
            }
        });
        // Header menus persist after a GM is converted; sidebar menus are
        // recreated. Keep the same factory and refresh action visibility.
        const auto teamActions = menu.actions().mid(firstTeamAction);
        const auto update = [activeChannel, teamActions] {
            const BackendChannel* channel = activeChannel();
            const bool visible = channel && (channel->type == BackendChannel::publicChannel
                || channel->type == BackendChannel::privateChannel);
            for (auto* action : teamActions)
                action->setVisible(visible);
        };
        QObject::connect(&menu, &QMenu::aboutToShow, &menu, update);
        update();
    }
    ContextMenus::install(menu, direct || group ? ContextMenus::Direct : ContextMenus::Channel,
        group ? std::function<ContextMenus::Group()>([activeChannel] {
            const auto* channel = activeChannel();
            return channel && channel->type == BackendChannel::privateChannel
                ? ContextMenus::Channel : ContextMenus::Direct;
        }) : std::function<ContextMenus::Group()>{});
}

} // namespace Mattermost
