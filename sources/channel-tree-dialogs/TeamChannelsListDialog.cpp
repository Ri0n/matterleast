/**
 * @file TeamChannelsListDialog.cpp
 * @brief Lazily loaded public-channel directory for one Mattermost team.
 */

#include "TeamChannelsListDialog.h"

#include <algorithm>
#include <utility>

#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QVBoxLayout>

#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/types/BackendTeam.h"
#include "channel-tree/ChannelIcons.h"
#include "channel-tree/ChannelTree.h"
#include "channel-tree-dialogs/CreateChannelDialog.h"
#include "info-dialogs/ChannelInfoDialog.h"
#include "navigation/AppNavigationService.h"
#include "backend/Account.h"
#include "ui/AvatarUtils.h"
#include "ui_FilterListDialog.h"
#include "widgets/LongListWidget.h"

namespace Mattermost {
namespace {

constexpr int ChannelRowHeight = 54;
constexpr int ChannelIconExtent = 18;
constexpr int MetaIconExtent = 14;

class ElidedLabel final : public QLabel
{
public:
    explicit ElidedLabel(const QString& text, QWidget* parent = nullptr)
        : QLabel(parent)
        , fullText_(text)
    {
        setMinimumWidth(0);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setTextInteractionFlags(Qt::NoTextInteraction);
        setToolTip(text);
        updateElision();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        updateElision();
    }

private:
    void updateElision()
    {
        const int availableWidth = std::max(1, width());
        QLabel::setText(fontMetrics().elidedText(
            fullText_, Qt::ElideRight, availableWidth));
    }

    QString fullText_;
};

class PublicChannelRow final : public QWidget
{
public:
    PublicChannelRow(BackendChannel& channel,
                     bool joined,
                     std::function<void(const QPoint&)> contextMenu,
                     std::function<void()> activated,
                     QWidget* parent = nullptr)
        : QWidget(parent)
        , contextMenu_(std::move(contextMenu))
        , activated_(std::move(activated))
    {
        // This is only LongListWidget's first estimate. The widget keeps its
        // natural dynamic size; LongListWidget measures the real sizeHint and
        // updates its height index exactly as it does for chat rows.
        setMinimumHeight(ChannelRowHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setCursor(Qt::PointingHandCursor);

        // Share the same text column between the title and metadata. The
        // icon column defines the indentation structurally, so font/icon
        // metrics and display scaling cannot make the two lines drift.
        auto* layout = new QGridLayout(this);
        layout->setContentsMargins(12, 6, 12, 6);
        layout->setHorizontalSpacing(8);
        layout->setVerticalSpacing(3);
        layout->setColumnStretch(1, 1);

        auto* icon = new QLabel(this);
        icon->setFixedSize(ChannelIconExtent, ChannelIconExtent);
        icon->setAlignment(Qt::AlignCenter);
        icon->setPixmap(ChannelIcons::channel().pixmap(
            ChannelIconExtent, ChannelIconExtent));
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(icon, 0, 0, Qt::AlignVCenter);

        auto* name = new ElidedLabel(channel.display_name, this);
        name->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(name, 0, 1);

        // Match Mattermost's Browse Channels information hierarchy: the second
        // line is membership/member-count/purpose metadata. Channel *header* is
        // intentionally not rendered here; it is often long rich content and
        // was what made the old directory look like a wall of text.
        auto* metaRow = new QHBoxLayout;
        metaRow->setContentsMargins(0, 0, 0, 0);
        metaRow->setSpacing(4);

        QFont metaFont = font();
        if (metaFont.pointSizeF() > 0.0) {
            metaFont.setPointSizeF(std::max(7.0, metaFont.pointSizeF() - 1.0));
        }

        auto makeMetaLabel = [this, &metaFont](const QString& text) {
            auto* label = new QLabel(text, this);
            label->setFont(metaFont);
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            return label;
        };

        if (joined) {
            auto* membership = makeMetaLabel(tr("✓ Joined"));
            QPalette membershipPalette = membership->palette();
            membershipPalette.setColor(
                QPalette::WindowText, AvatarUtils::statusColor(QStringLiteral("online")));
            membership->setPalette(membershipPalette);
            metaRow->addWidget(membership);

            auto* dot = makeMetaLabel(QStringLiteral("·"));
            dot->setEnabled(false);
            metaRow->addWidget(dot);
        }

        auto* membersIcon = new QLabel(this);
        membersIcon->setFixedSize(MetaIconExtent, MetaIconExtent);
        membersIcon->setPixmap(ChannelIcons::member().pixmap(
            QSize(MetaIconExtent, MetaIconExtent), QIcon::Disabled));
        membersIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
        metaRow->addWidget(membersIcon, 0, Qt::AlignVCenter);

        auto* memberCount = makeMetaLabel(
            channel.member_count >= 0
                ? QString::number(channel.member_count)
                : QStringLiteral("…"));
        memberCount->setEnabled(false);
        metaRow->addWidget(memberCount);

        const QString purpose = channel.purpose.trimmed();
        if (!purpose.isEmpty()) {
            auto* dot = makeMetaLabel(QStringLiteral("·"));
            dot->setEnabled(false);
            metaRow->addWidget(dot);

            auto* purposeLabel = new ElidedLabel(purpose, this);
            purposeLabel->setFont(metaFont);
            purposeLabel->setEnabled(false);
            purposeLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
            metaRow->addWidget(purposeLabel, 1);
        } else {
            metaRow->addStretch(1);
        }

        layout->addLayout(metaRow, 1, 1);

        connect(this, &QWidget::customContextMenuRequested, this,
                [this](const QPoint& pos) {
            if (contextMenu_) {
                contextMenu_(mapToGlobal(pos));
            }
        });
    }

protected:
    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event && event->button() == Qt::LeftButton && activated_) {
            activated_();
            event->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }

    void paintEvent(QPaintEvent* event) override
    {
        QWidget::paintEvent(event);
        QPainter painter(this);
        QColor separator = palette().color(QPalette::Mid);
        separator.setAlpha(70);
        painter.fillRect(0, height() - 1, width(), 1, separator);
    }

private:
    std::function<void(const QPoint&)> contextMenu_;
    std::function<void()> activated_;
};

class PublicChannelLongList final : public LongListWidget
{
public:
    using Factory = std::function<QWidget*(int)>;

    PublicChannelLongList(Factory factory, QWidget* parent)
        : LongListWidget(parent)
        , factory_(std::move(factory))
    {
    }

protected:
    QWidget* createItemWidget(int index) override
    {
        return factory_ ? factory_(index) : nullptr;
    }

private:
    Factory factory_;
};

} // namespace

TeamChannelsListDialog::TeamChannelsListDialog(
    Backend& backend,
    const FilterListDialogConfig& cfg,
    BackendTeam& team,
    QWidget* parent, Account& account)
    : FilterListDialog(parent)
    , backend(backend)
    , account_(&account)
    , team(team)
    , directory(backend, team)
{
    setupVirtualList(cfg);
    connect(&directory, &PublicChannelDirectory::resetting, this, [this] {
        channelList->setItemCount(0);
    });
    connect(&directory, &PublicChannelDirectory::itemCountChanged,
            channelList, &LongListWidget::setItemCount);
    connect(&directory, &PublicChannelDirectory::rangeAvailable, this, [this](int first, int last) {
        channelList->setRangeAvailable(first, last);
    });
    connect(&directory, &PublicChannelDirectory::rangeFinished,
            channelList, &LongListWidget::finishRangeRequest);
    connect(&directory, &PublicChannelDirectory::stateChanged,
            this, &TeamChannelsListDialog::updateCountLabel);
    connect(&directory, &PublicChannelDirectory::memberCountsChanged, this, [this](const QStringList& ids) {
        for (int index : channelList->materializedIndices()) {
            auto* channel = directory.channelAt(index);
            if (channel && ids.contains(channel->id)) channelList->replaceItem(index);
        }
    });
    connect(&directory, &PublicChannelDirectory::retired, this, [this] {
        setEnabled(false);
        reject();
    });
    channelList->setItemCount(directory.itemCount());
    ui->usersCountLabel->setText(tr("Loading channels…"));
}

TeamChannelsListDialog* TeamChannelsListDialog::showForTeam(Account& account,
                                            BackendTeam& team, QWidget* parent)
{
    auto* backend = account.backend();
    if (!backend || account.storage()->getTeamById(team.id) != &team) return nullptr;
    FilterListDialogConfig dialogCfg {
        tr("Public Channels - Mattermost"),
        tr("Public Channels in team '%1':").arg(team.display_name),
        tr("Filter channels by name:"),
        QDialogButtonBox::Close,
        QString()
    };

    auto* dialog = new TeamChannelsListDialog(*backend, dialogCfg, team, parent, account);
    dialog->show();
    return dialog;
}

void TeamChannelsListDialog::setupVirtualList(const FilterListDialogConfig& cfg)
{
    FilterListDialog::create(cfg);

    auto* createButton = ui->buttonBox->addButton(
        tr("Create channel…"), QDialogButtonBox::ActionRole);
    createButton->setToolTip(tr("Create a public or private channel"));
    connect(createButton, &QPushButton::clicked,
            this, &TeamChannelsListDialog::openCreateChannelDialog);

    ui->tableWidget->hide();
    const int tableIndex = ui->verticalLayout->indexOf(ui->tableWidget);

    channelList = new PublicChannelLongList(
        [this](int index) { return createChannelRow(index); }, this);
    channelList->setDefaultItemHeight(ChannelRowHeight);
    channelList->setMaterializationLimit(120);
    channelList->setRequestBlockSize(32);
    channelList->setPrefetchScreens(1);
    ui->verticalLayout->insertWidget(std::max(0, tableIndex), channelList, 1);

    connect(channelList, &LongListWidget::rangeRequested, this,
            [this](int first, int last, LongListWidget::RequestReason, quint64) {
        directory.requestRange(first, last);
    });

    // FilterListDialog's legacy handler only knows about its hidden QTableWidget.
    // Replace it with server-backed search so unloaded channels remain searchable.
    QObject::disconnect(ui->filterLineEdit, nullptr, this, nullptr);
    connect(ui->filterLineEdit, &QLineEdit::textEdited,
            &directory, &PublicChannelDirectory::setSearchText);
}

QWidget* TeamChannelsListDialog::createChannelRow(int index)
{
    auto* channel = directory.channelAt(index);
    if (!channel) return nullptr;
    const QPointer<BackendChannel> guard(channel);
    return new PublicChannelRow(
        *channel, directory.isJoined(*channel),
        [this, guard](const QPoint& globalPos) {
            if (guard) showChannelContextMenu(guard.data(), globalPos);
        },
        [this, guard] {
            if (guard) activateChannel(guard.data());
        },
        channelList);
}

void TeamChannelsListDialog::activateChannel(BackendChannel* channel)
{
    if (!directory.active() || !account_ || account_->backend() != &backend || !channel) return;
    QPointer<TeamChannelsListDialog> guard(this);
    directory.openChannel(*channel, [guard](const QString& channelId) {
        if (!guard || !guard->directory.active() || !guard->account_
            || guard->account_->backend() != &guard->backend) return;
        guard->account_->navigation().openChannel(channelId);
        if (guard) guard->accept();
    });
}

void TeamChannelsListDialog::openCreateChannelDialog()
{
    if (!directory.active()) return;
    auto* dialog = new CreateChannelDialog(team, this);
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        if (!directory.active()) return;
        const QString name = dialog->channelName();
        const QString displayName = dialog->displayName();
        const QString purpose = dialog->purpose();
        const bool privateChannel = dialog->isPrivateChannel();

        QPointer<TeamChannelsListDialog> guard(this);
        backend.createChannel(
            team, name, displayName, purpose, privateChannel,
            [guard](BackendChannel& channel) {
                if (!guard || !guard->directory.active() || !guard->account_
                    || guard->account_->backend() != &guard->backend) return;
                guard->account_->navigation().openChannel(channel.id);
                if (guard) guard->accept();
            });
    });
    dialog->show();
}

void TeamChannelsListDialog::showChannelContextMenu(BackendChannel* channel,
                                                     const QPoint& globalPos)
{
    if (!directory.active()) return;
    if (!channel) {
        return;
    }
    auto* menu = new QMenu(this);
    addContextMenuActions(*menu, QVariant::fromValue(channel));
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(globalPos);
}

void TeamChannelsListDialog::addContextMenuActions(QMenu& menu,
                                                    const QVariant& selectedItemData)
{
    if (!directory.active()) return;
    BackendChannel* channel = selectedItemData.value<BackendChannel*>();
    if (!channel) {
        return;
    }
    const QPointer<BackendChannel> guard(channel);
    menu.addAction(directory.isJoined(*channel) ? tr("Open channel")
                                                 : tr("Join this channel"),
                   this, [this, guard] { if (guard) activateChannel(guard.data()); });
    menu.addAction(tr("View channel details"), this, [this, guard] {
        if (!directory.active() || !guard) return;
        auto* dialog = new ChannelInfoDialog(*guard, this);
        dialog->show();
    });
}

void TeamChannelsListDialog::setItemCountLabel(uint32_t count)
{
    ui->usersCountLabel->setText(QString::number(count)
        + (count == 1 ? tr(" channel") : tr(" channels")));
}

void TeamChannelsListDialog::updateCountLabel()
{
    if (directory.searching()) {
        ui->usersCountLabel->setText(tr("Searching…"));
        return;
    }
    if (directory.failed()) {
        ui->usersCountLabel->setText(directory.searchMode()
            ? tr("Could not search channels") : tr("Could not load channels"));
        return;
    }
    const auto count = directory.concreteCount();
    if (directory.hasMore()) {
        ui->usersCountLabel->setText(QString::number(count) + QStringLiteral("+ channels"));
    } else {
        setItemCountLabel(static_cast<uint32_t>(count));
    }
}

} // namespace Mattermost
