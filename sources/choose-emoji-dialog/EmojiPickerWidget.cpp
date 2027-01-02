#include "ui/CompactPushButton.h"
#include "ui/ApplicationAppearance.h"
#include "EmojiPickerWidget.h"

#include <algorithm>
#include <functional>
#include <utility>

#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QHash>
#include <QSet>
#include <QScreen>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "EmojiDialogSupport.h"
#include "Settings.h"
#include "backend/Backend.h"
#include "backend/CustomEmojiService.h"
#include "backend/emoji/EmojiInfo.h"
#include "backend/emoji/EmojiRegistry.h"
#include "options/MLOptions.h"
#include "ui/EmojiRaster.h"
#include "ui/HoverEmoji.h"
#include "ui/FlowLayout.h"
#include "ui/OverlayScrollBarManager.h"

namespace Mattermost {
namespace {

constexpr int EmojiButtonExtent = 32;
constexpr int EmojiTabExtent = 30;
constexpr int EmojiTabGlyphPointSize = 15;
constexpr int MaxSearchResults = 180;
constexpr char EmojiNameProperty[] = "mattermostEmojiName";
constexpr char EmojiValueProperty[] = "mattermostEmojiValue";
constexpr char EmojiBaseNameProperty[] = "mattermostEmojiBaseName";

class EmojiFlowHost final : public QWidget
{
public:
    explicit EmojiFlowHost(QWidget* parent = nullptr)
        : QWidget(parent)
        , flowLayout_(new FlowLayout(this))
    {
        QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
    }

    FlowLayout* emojiLayout() const
    {
        return flowLayout_;
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        const int requiredHeight =
            flowLayout_->heightForWidth(std::max(1, width()));
        if (minimumHeight() != requiredHeight) {
            setMinimumHeight(requiredHeight);
            updateGeometry();
        }
    }

private:
    FlowLayout* flowLayout_ = nullptr;
};

class EmojiTabButton final : public QAbstractButton
{
public:
    explicit EmojiTabButton(QWidget* parent = nullptr)
        : QAbstractButton(parent)
    {
        setProperty(MenuFeedbackProperty, true);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setFixedSize(EmojiTabExtent, EmojiTabExtent);
        setFont(EmojiDialogSupport::emojiButtonFont(
            font(), EmojiTabGlyphPointSize));
    }

    void setTabIcon(const QIcon& icon)
    {
        tabIcon_ = icon;
        update();
    }

    QSize sizeHint() const override
    {
        return QSize(EmojiTabExtent, EmojiTabExtent);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const auto feedback = buttonColors(*this);
        paintButtonFeedback(painter, *this, feedback, ButtonSelection::Tinted);

        if (!tabIcon_.isNull()) {
            const QSize iconSize(20, 20);
            const QRect iconRect(
                (width() - iconSize.width()) / 2,
                (height() - iconSize.height()) / 2,
                iconSize.width(),
                iconSize.height());
            tabIcon_.paint(&painter, iconRect, Qt::AlignCenter,
                           isEnabled() ? QIcon::Normal : QIcon::Disabled);
            return;
        }

        painter.setPen(buttonInk(*this, feedback, palette().color(QPalette::ButtonText)));
        painter.setFont(font());
        painter.drawText(rect(), Qt::AlignCenter, text());
    }

    bool event(QEvent* event) override
    {
        const bool handled = QAbstractButton::event(event);
        if (event->type() == QEvent::Enter
            || event->type() == QEvent::Leave) {
            update();
        }
        return handled;
    }

private:
    QIcon tabIcon_;
};

class EmojiButton final : public CompactPushButton
{
public:
    explicit EmojiButton(QWidget* parent = nullptr)
        : CompactPushButton(parent)
    {
        setProperty(MenuFeedbackProperty, true);
        _longPressTimer.setSingleShot(true);
        _longPressTimer.setInterval(QApplication::startDragTime());
        QObject::connect(&_longPressTimer, &QTimer::timeout, this, [this] {
            if (!_longPressHandler) {
                return;
            }
            _longPressTriggered = true;
            setDown(false);
            releaseMouse();
            _longPressHandler();
        });
    }

    void setLongPressHandler(std::function<void()> handler)
    {
        _longPressHandler = std::move(handler);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        _longPressTriggered = false;
        if (event && event->button() == Qt::LeftButton && _longPressHandler) {
            _pressPosition = event->pos();
            _longPressTimer.start();
        }
        QPushButton::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (_longPressTimer.isActive() && event
            && (event->pos() - _pressPosition).manhattanLength()
                > QApplication::startDragDistance()) {
            _longPressTimer.stop();
        }
        QPushButton::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        _longPressTimer.stop();
        if (_longPressTriggered && event
            && event->button() == Qt::LeftButton) {
            _longPressTriggered = false;
            setDown(false);
            event->accept();
            return;
        }
        QPushButton::mouseReleaseEvent(event);
    }

private:
    QTimer _longPressTimer;
    QPoint _pressPosition;
    bool _longPressTriggered = false;
    std::function<void()> _longPressHandler;
};

int tabIndexForCategory(uint32_t categoryIdx)
{
    int tabIndex = 0;
    for (uint32_t index = 0; index < categoryIdx; ++index) {
        if (index != EmojiCategory::component) {
            ++tabIndex;
        }
    }
    return tabIndex;
}

const uint32_t indexForCategoryTab[EmojiCategory::COUNT] = {
    0,
    98,
    0,
    1,
    2,
    0,
    30,
    1,
    120,
    0,
    0,
};

QScrollArea* createEmojiScrollArea(QWidget* parent)
{
    auto* area = new QScrollArea(parent);
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    area->setBackgroundRole(QPalette::Base);
    area->setAutoFillBackground(true);
    area->viewport()->setBackgroundRole(QPalette::Base);
    area->viewport()->setAutoFillBackground(true);
    OverlayScrollBarManager::setEdgeNavigationButtonsEnabled(*area, false);
    return area;
}

void useBaseBackground(QWidget& widget)
{
    widget.setBackgroundRole(QPalette::Base);
    widget.setAutoFillBackground(true);
}


} // namespace

// Keep the ordered browse names independent of registry eviction. Only the
// visible rows and one extra row on either side own buttons and animations.
class EmojiPickerWidget::CustomGrid final : public QWidget
{
public:
    explicit CustomGrid(EmojiPickerWidget* picker)
        : QWidget(picker), picker_(picker), area_(createEmojiScrollArea(this))
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(area_);
        auto* content = new QWidget;
        useBaseBackground(*content);
        area_->setWidget(content);
        area_->viewport()->installEventFilter(this);
        connect(area_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
            failedPage_ = false;
            refresh();
        });
    }

    void bind(bool reset)
    {
        disconnect(ready_);
        disconnect(failed_);
        pending_ = false;
        failedPage_ = false;
        if (reset) {
            for (auto* button : buttons_) {
                button->hide();
                button->setEnabled(false);
                button->deleteLater();
            }
            buttons_.clear();
            names_.clear();
            known_.clear();
            previousPage_.clear();
            page_ = 0;
            more_ = true;
            area_->verticalScrollBar()->setValue(0);
        }
        if (picker_->backend_ && picker_->registry_) {
            auto& service = CustomEmojiService::instance(*picker_->backend_);
            ready_ = connect(&service, &CustomEmojiService::browsePageReady, this,
                [this](int page, const QStringList& names, bool more) {
                    if (!pending_ || page != page_)
                        return;
                    pending_ = false;
                    ++page_;
                    // Stop if a server ignores the page parameter.
                    more_ = more && names != previousPage_;
                    previousPage_ = names;
                    for (const auto& name : names)
                        append(name);
                    refresh();
                });
            failed_ = connect(&service, &CustomEmojiService::browsePageFailed, this,
                [this](int page) {
                    if (page == page_) {
                        pending_ = false;
                        failedPage_ = true;
                    }
                });
        }
        if (picker_->stackWidget_->currentWidget() == this)
            activate();
    }

    void activate()
    {
        failedPage_ = false;
        const auto emojis = picker_->registry_
            ? picker_->registry_->getAllEmojis(EmojiCategory::custom, 0)
            : EmojiInfo::getAllBuiltInEmojis(EmojiCategory::custom, 0);
        for (const auto& emoji : emojis)
            append(emoji.name);
        refresh(true);
    }

    void imageAdded(const QString& name)
    {
        if (!names_.isEmpty())
            append(name);
    }

    void append(const QString& name)
    {
        if (!known_.contains(name)) {
            known_.insert(name);
            names_.append(name);
        }
    }

    void refresh(bool checkImages = false)
    {
        if (picker_->stackWidget_->currentWidget() != this || names_.isEmpty() || refreshing_)
            return;
        QScopedValueRollback<bool> guard(refreshing_, true);
        constexpr int step = EmojiButtonExtent + 4;
        const int columns = std::max(1, area_->viewport()->width() / step);
        const int count = int(names_.size());
        const int rows = (count + columns - 1) / columns;
        auto* content = area_->widget();
        content->setMinimumHeight(8 + rows * step);
        const int top = area_->verticalScrollBar()->value();
        const int bottom = top + area_->viewport()->height();
        const int first = std::max(0, top / step - 1) * columns;
        const int end = std::min(count, (bottom / step + 2) * columns);
        for (auto it = buttons_.begin(); it != buttons_.end();) {
            if (it.key() >= first && it.key() < end) {
                ++it;
                continue;
            }
            it.value()->hide();
            it.value()->deleteLater();
            it = buttons_.erase(it);
        }
        for (int i = first; i < end; ++i) {
            auto* button = buttons_.value(i);
            if (button && !checkImages) {
                button->move((i % columns) * step, 8 + (i / columns) * step);
                continue;
            }
            const QString name = names_.at(i);
            const auto emoji = picker_->registry_ ? picker_->registry_->resolveByName(name)
                                                  : EmojiInfo::resolveBuiltInByName(name);
            if (!emoji)
                continue;
            if (button && button->property(EmojiValueProperty).toString() != emoji->unicodeString) {
                button->hide();
                button->deleteLater();
                button = nullptr;
            }
            if (!button) {
                button = picker_->createEmojiButton(*emoji, content);
                buttons_.insert(i, button);
            }
            button->move((i % columns) * step, 8 + (i / columns) * step);
            button->show();
        }
        if (isVisible() && picker_->backend_ && picker_->registry_ && more_
            && !pending_ && !failedPage_ && (page_ == 0 || end == count)) {
            pending_ = true;
            CustomEmojiService::instance(*picker_->backend_).requestBrowsePage(page_);
        }
    }

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
            QTimer::singleShot(0, this, [this] { refresh(); });
        return QWidget::eventFilter(object, event);
    }

private:
    EmojiPickerWidget* picker_;
    QScrollArea* area_;
    QMetaObject::Connection ready_, failed_;
    QStringList names_;
    QStringList previousPage_;
    QSet<QString> known_;
    QHash<int, QPushButton*> buttons_;
    int page_ = 0;
    bool refreshing_ = false;
    bool more_ = true;
    bool pending_ = false;
    bool failedPage_ = false;
};

EmojiPickerWidget::EmojiPickerWidget(QWidget* parent)
    : QWidget(parent)
{
    useBaseBackground(*this);

    auto* skinToneOption = MLOptions::instance()->optionObject<int>(
        EMOJI_DEFAULT_SKIN_TONE,
        EMOJI_DEFAULT_SKIN_TONE_DEFAULT);
    defaultSkinTone_ = qBound(
        0,
        skinToneOption->value().toInt(),
        static_cast<int>(EmojiSkinTone::COUNT) - 1);
    connect(skinToneOption, &MLOptionObject::changed,
            this, [this](const QVariant& value) {
        const int tone = qBound(
            0,
            value.toInt(),
            static_cast<int>(EmojiSkinTone::COUNT) - 1);
        if (tone == defaultSkinTone_) {
            return;
        }
        defaultSkinTone_ = tone;
        refreshDefaultSkinToneButtons();
    });

    auto* genderOption = MLOptions::instance()->optionObject<int>(
        EMOJI_DEFAULT_GENDER, EMOJI_DEFAULT_GENDER_DEFAULT);
    defaultGender_ = qBound(0, genderOption->value().toInt(), int(EmojiGender::COUNT) - 1);
    connect(genderOption, &MLOptionObject::changed, this, [this](const QVariant& value) {
        const int gender = qBound(0, value.toInt(), int(EmojiGender::COUNT) - 1);
        if (gender == defaultGender_)
            return;
        defaultGender_ = gender;
        if (stackWidget_->count() > 0) {
            const int people = tabIndexForCategory(EmojiCategory::people);
            auto* tab = stackWidget_->widget(people);
            if (auto* area = tab->findChild<QScrollArea*>())
                delete area;
            if (stackWidget_->currentIndex() == people)
                populateCategory(people);
            updateSearchResults(searchEdit_->text());
        }
    });

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(4);
    rootLayout->setContentsMargins(4, 4, 4, 4);

    searchEdit_ = new QLineEdit(this);
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setPlaceholderText(tr("Search emoji…"));
    searchEdit_->setAccessibleName(tr("Search emoji"));
    rootLayout->addWidget(searchEdit_);

    categoryBar_ = new QWidget(this);
    categoryBar_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    rootLayout->addWidget(categoryBar_);

    categoryBarLayout_ = new QHBoxLayout(categoryBar_);
    categoryBarLayout_->setContentsMargins(0, 0, 0, 0);
    categoryBarLayout_->setSpacing(0);
    categoryBarLayout_->addStretch(1);

    categoryButtonGroup_ = new QButtonGroup(this);
    categoryButtonGroup_->setExclusive(true);

    stackWidget_ = new QStackedWidget(this);
    stackWidget_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    rootLayout->addWidget(stackWidget_, 1);

    connect(stackWidget_, &QStackedWidget::currentChanged,
            this, &EmojiPickerWidget::syncCurrentTabButton);
    connect(stackWidget_, &QStackedWidget::currentChanged,
            this, &EmojiPickerWidget::populateCategory);

    searchTimer_ = new QTimer(this);
    searchTimer_->setSingleShot(true);
    searchTimer_->setInterval(100);
    connect(searchTimer_, &QTimer::timeout, this, [this] {
        const QString text = searchEdit_->text();
        updateSearchResults(text);
        const QString search =
            EmojiDialogSupport::customEmojiServerSearchTerm(text);
        if (backend_ && !search.isEmpty()) {
            CustomEmojiService::instance(*backend_).searchEmojis(search);
        }
    });
    connect(searchEdit_, &QLineEdit::textChanged, this,
            [this](const QString& text) {
        if (EmojiDialogSupport::normalizeSearchTerm(text).isEmpty()) {
            searchTimer_->stop();
            removeSearchTab();
            return;
        }
        searchTimer_->start();
    });

    customEmojiRefreshTimer_ = new QTimer(this);
    customEmojiRefreshTimer_->setSingleShot(true);
    customEmojiRefreshTimer_->setInterval(50);
    connect(customEmojiRefreshTimer_, &QTimer::timeout, this, [this] {
        if (customGrid_)
            customGrid_->refresh(true);
        if (searchTab_ && stackWidget_->currentWidget() == searchTab_
            && !EmojiDialogSupport::normalizeSearchTerm(
                searchEdit_->text()).isEmpty()) {
            updateSearchResults(searchEdit_->text());
        }
    });
}

void EmojiPickerWidget::setContext(EmojiRegistry* registry, Backend* session)
{
    QObject::disconnect(backendDestroyedConnection_);
    QObject::disconnect(sessionEndingConnection_);
    backend_ = session;
    if (session) {
        backendDestroyedConnection_ = connect(session, &QObject::destroyed,
            this, [this] { setContext(registry_.data(), nullptr); });
        sessionEndingConnection_ = connect(session, &Backend::sessionEnding,
            this, [this] { setContext(registry_.data(), nullptr); });
    }

    const bool reset = registry_ != registry || !registry;
    if (reset) {
        QObject::disconnect(customEmojiConnection_);
        QObject::disconnect(registryDestroyedConnection_);
        registry_ = registry;
        customEmojiRefreshTimer_->stop();
        resetSearch();
        if (registry) {
            customEmojiConnection_ = connect(registry, &EmojiRegistry::customEmojiAdded,
                this, [this](const QString& name) {
                    if (customGrid_)
                        customGrid_->imageAdded(name);
                    if (!customEmojiRefreshTimer_->isActive())
                        customEmojiRefreshTimer_->start();
                });
            registryDestroyedConnection_ = connect(registry, &QObject::destroyed,
                this, [this] { setContext(nullptr, nullptr); });
        }
    }
    if (customGrid_)
        customGrid_->bind(reset);
}

void EmojiPickerWidget::prepare()
{
    createEmojiTabs();
    resetSearch();
}

void EmojiPickerWidget::resetSearch()
{
    if (searchTimer_) {
        searchTimer_->stop();
    }
    searchEdit_->clear();
    removeSearchTab();
}

void EmojiPickerWidget::focusSearch()
{
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
}

void EmojiPickerWidget::populateCategory(int index)
{
    auto* tab = stackWidget_->widget(index);
    if (!tab || tab == searchTab_)
        return;
    if (tab == customGrid_) {
        customGrid_->activate();
        return;
    }
    if (tab->layout()->count())
        return;
    const uint32_t categoryIndex = index < EmojiCategory::component ? index : index + 1;
    auto* pageLayout = tab->layout();
    QScrollArea* scrollArea = createEmojiScrollArea(tab);
    auto* content = new QWidget;
    useBaseBackground(*content);

    auto* contentLayout = new QVBoxLayout(content);
    contentLayout->setSpacing(4);
    contentLayout->setContentsMargins(0, 8, 0, 0);

    auto* flowHost = new EmojiFlowHost(content);
    auto* flowLayout = flowHost->emojiLayout();
    contentLayout->addWidget(flowHost, 0);
    contentLayout->addStretch(1);

    scrollArea->setWidget(content);
    pageLayout->addWidget(scrollArea);

    const auto emojis = EmojiInfo::getAllBuiltInEmojis(categoryIndex, 0);
    for (const Emoji& emoji : emojis) {
        if (categoryIndex == EmojiCategory::people && defaultGender_ != EmojiGender::none) {
            const auto family = EmojiInfo::genderFamily(emoji.name);
            if (!family.isEmpty() && family.first() != emoji.name)
                continue;
        }
        QPushButton* pushButton = createEmojiButton(
            emoji, flowLayout->parentWidget());
        flowLayout->addWidget(pushButton);
    }
}

void EmojiPickerWidget::createEmojiTabs()
{
    if (stackWidget_->count())
        return;
    for (uint32_t category = 0; category < EmojiCategory::COUNT; ++category) {
        if (category == EmojiCategory::component)
            continue;
        QWidget* tab;
        QIcon icon;
        QString glyph;
        if (category == EmojiCategory::custom) {
            customGrid_ = new CustomGrid(this);
            tab = customGrid_;
            icon = QIcon(QStringLiteral(":/img/mattermost-emoji.png"));
        } else {
            tab = new QWidget;
            auto* layout = new QVBoxLayout(tab);
            layout->setContentsMargins(0, 0, 0, 0);
            const auto emojis = EmojiInfo::getAllBuiltInEmojis(category, 0);
            glyph = emojis.value(int(indexForCategoryTab[category])).unicodeString;
        }
        tab->setObjectName(QStringLiteral("tab") + QString::number(category));
        useBaseBackground(*tab);
        const int index = stackWidget_->addWidget(tab);
        setTabPresentation(index, glyph, categoryDisplayNames[category], icon);
    }
    customGrid_->bind(true);
}

void EmojiPickerWidget::setTabPresentation(
    int index,
    const QString& glyph,
    const QString& toolTip,
    const QIcon& icon)
{
    while (categoryButtons_.size() <= index) {
        categoryButtons_.push_back(nullptr);
    }

    auto* button =
        static_cast<EmojiTabButton*>(categoryButtons_.at(index));
    if (!button) {
        button = new EmojiTabButton(categoryBar_);
        categoryButtons_[index] = button;
        categoryButtonGroup_->addButton(button, index);
        categoryBarLayout_->insertWidget(index, button);
        connect(button, &QAbstractButton::clicked,
                this, [this, index] {
            if (index >= 0 && index < stackWidget_->count()) {
                searchTimer_->stop();
                if (stackWidget_->widget(index) == searchTab_)
                    updateSearchResults(searchEdit_->text());
                else
                    stackWidget_->setCurrentIndex(index);
            }
        });
    }

    button->setText(glyph);
    button->setTabIcon(icon);
    button->setToolTip(toolTip);
    button->setAccessibleName(toolTip);
    button->setChecked(index == stackWidget_->currentIndex());
}

void EmojiPickerWidget::removeTabPresentation(int index)
{
    if (index < 0 || index >= categoryButtons_.size()) {
        return;
    }

    QAbstractButton* button = categoryButtons_.at(index);
    if (button) {
        categoryButtonGroup_->removeButton(button);
        delete button;
    }
    categoryButtons_.removeAt(index);
}

void EmojiPickerWidget::syncCurrentTabButton(int index)
{
    for (int i = 0; i < categoryButtons_.size(); ++i) {
        if (QAbstractButton* button = categoryButtons_.at(i)) {
            button->setChecked(i == index);
        }
    }
}

void EmojiPickerWidget::updateSearchResults(const QString& text)
{
    const QString search =
        EmojiDialogSupport::normalizeSearchTerm(text);
    if (search.isEmpty()) {
        removeSearchTab();
        return;
    }

    if (searchReturnTabIndex_ < 0) {
        searchReturnTabIndex_ = stackWidget_->currentIndex();
    }

    QVector<Emoji> searchable;
    for (uint32_t category = 0; category < EmojiCategory::COUNT; ++category) {
        if (category != EmojiCategory::component)
            searchable += category == EmojiCategory::custom && registry_
                ? registry_->getAllEmojis(category, 0)
                : EmojiInfo::getAllBuiltInEmojis(category, 0);
    }
    QVector<Emoji> matches;
    matches.reserve(MaxSearchResults);

    QSet<QString> selectedNames;
    for (int pass = 0;
         pass < 2 && matches.size() < MaxSearchResults;
         ++pass) {
        for (const Emoji& emoji : searchable) {
            const QString name =
                EmojiDialogSupport::normalizeSearchTerm(emoji.name);
            const bool prefix = name.startsWith(search);
            const bool matchesTerm =
                EmojiDialogSupport::matchesSearch(name, search);
            if ((pass == 0) != prefix || !matchesTerm) {
                continue;
            }
            if (defaultGender_ != EmojiGender::none) {
                const auto selectedName = EmojiInfo::preferredGenderName(emoji.name, defaultGender_);
                if (selectedNames.contains(selectedName))
                    continue;
                selectedNames.insert(selectedName);
            }
            matches.push_back(emoji);
            if (matches.size() >= MaxSearchResults) {
                break;
            }
        }
    }

    if (!searchTab_) {
        searchTab_ = new QWidget;
        useBaseBackground(*searchTab_);
        auto* layout = new QVBoxLayout(searchTab_);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        const int index = stackWidget_->addWidget(searchTab_);
        setTabPresentation(index, QStringLiteral("\U0001F50D"), tr("Search"));
    }
    auto* pageLayout = static_cast<QVBoxLayout*>(searchTab_->layout());
    if (pageLayout->count())
        delete pageLayout->itemAt(0)->widget();

    if (matches.isEmpty()) {
        auto* emptyLabel =
            new QLabel(tr("No emoji found"), searchTab_);
        emptyLabel->setAlignment(Qt::AlignCenter);
        pageLayout->addWidget(emptyLabel, 1);
    } else {
        QScrollArea* scrollArea = createEmojiScrollArea(searchTab_);
        auto* content = new QWidget;
        useBaseBackground(*content);

        auto* contentLayout = new QVBoxLayout(content);
        contentLayout->setContentsMargins(0, 8, 0, 0);
        contentLayout->setSpacing(0);

        auto* flowHost = new EmojiFlowHost(content);
        auto* flowLayout = flowHost->emojiLayout();

        for (const Emoji& emoji : matches) {
            flowLayout->addWidget(createEmojiButton(emoji, flowHost));
        }

        contentLayout->addWidget(flowHost, 0);
        contentLayout->addStretch(1);
        scrollArea->setWidget(content);
        pageLayout->addWidget(scrollArea);
    }

    stackWidget_->setCurrentWidget(searchTab_);
}

void EmojiPickerWidget::removeSearchTab()
{
    if (!searchTab_) {
        searchReturnTabIndex_ = -1;
        return;
    }

    if (stackWidget_->currentWidget() == searchTab_ && searchReturnTabIndex_ >= 0
        && stackWidget_->count() > 0) {
        stackWidget_->setCurrentIndex(
            qBound(0,
                   searchReturnTabIndex_,
                   stackWidget_->count() - 1));
    }
    const int searchIndex = stackWidget_->indexOf(searchTab_);
    if (searchIndex >= 0) {
        stackWidget_->removeWidget(searchTab_);
        removeTabPresentation(searchIndex);
    }
    delete searchTab_;
    searchTab_ = nullptr;

    searchReturnTabIndex_ = -1;
}

int EmojiPickerWidget::defaultSkinTone() const
{
    return defaultSkinTone_;
}

void EmojiPickerWidget::updateSkinToneButton(
    QPushButton* button, const QString& baseName)
{
    if (!button || baseName.isEmpty()) {
        return;
    }

    const QVector<Emoji> variants = EmojiInfo::skinToneVariantsByName(
        EmojiInfo::preferredGenderName(baseName, defaultGender_));
    if (variants.isEmpty()) {
        return;
    }

    const Emoji& selected = variants.at(std::min(
        defaultSkinTone(),
        static_cast<int>(variants.size()) - 1));
    button->setText(selected.unicodeString);
    button->setToolTip(
        selected.name + QLatin1Char('\n')
        + (EmojiInfo::genderFamily(baseName).isEmpty()
            ? tr("Hold to choose skin tone") : tr("Hold to choose gender and skin tone")));
    button->setProperty(EmojiNameProperty, selected.name);
    button->setProperty(EmojiValueProperty, selected.unicodeString);
}

void EmojiPickerWidget::refreshDefaultSkinToneButtons()
{
    const auto buttons = findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        const QString baseName =
            button->property(EmojiBaseNameProperty).toString();
        if (!baseName.isEmpty()) {
            updateSkinToneButton(button, baseName);
        }
    }
}

QPushButton* EmojiPickerWidget::createEmojiButton(
    const Emoji& emoji, QWidget* parent)
{
    auto* button = new EmojiButton(parent);
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    button->setFixedSize(QSize(EmojiButtonExtent, EmojiButtonExtent));
    button->setFont(EmojiDialogSupport::emojiButtonFont(QFont()));
    button->setFlat(true);

    const QVector<Emoji> variants =
        EmojiInfo::skinToneVariantsByName(emoji.name);
    Emoji selected = emoji;
    if (!variants.isEmpty()) {
        button->setProperty(EmojiBaseNameProperty, emoji.name);
        button->setLongPressHandler([this, button, baseName = emoji.name] {
            showSkinTonePopup(button, baseName);
        });
        updateSkinToneButton(button, emoji.name);
        selected.name = button->property(EmojiNameProperty).toString();
        selected.unicodeString =
            button->property(EmojiValueProperty).toString();
    } else {
        button->setText(selected.unicodeString);
        button->setToolTip(selected.name);
        button->setProperty(EmojiNameProperty, selected.name);
        button->setProperty(EmojiValueProperty, selected.unicodeString);
    }

    const QString imagePath = EmojiRaster::sourcePath(EmojiRegistry::presentationImagePath(selected));
    if (!imagePath.isEmpty()) {
        button->setText(QString());
        const QString smoothed =
            EmojiRaster::smoothedPath(imagePath, QSize(24, 24));
        const QIcon still(smoothed.isEmpty() ? imagePath : smoothed);
        button->setIcon(still);
        button->setIconSize(QSize(24, 24));
        HoverEmoji::bind(button, imagePath, button->iconSize(), [button, still](const QPixmap& frame) {
            button->setIcon(frame.isNull() ? still : QIcon(frame));
        });
    }

    connect(button, &QPushButton::clicked, this, [this, button] {
        Emoji chosen;
        chosen.name = button->property(EmojiNameProperty).toString();
        chosen.unicodeString =
            button->property(EmojiValueProperty).toString();
        emit emojiChosen(chosen);
    });
    return button;
}

void EmojiPickerWidget::showSkinTonePopup(
    QPushButton* sourceButton, const QString& baseName)
{
    if (!sourceButton) {
        return;
    }

    const QVector<Emoji> variants =
        EmojiInfo::skinToneVariantsByName(baseName);
    if (variants.isEmpty()) {
        return;
    }

    auto* popup = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint);
    popup->setObjectName(QStringLiteral("emojiSkinTonePopup"));
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setFrameShape(QFrame::StyledPanel);
    followMenuAppearance(popup);

    auto* layout = new QVBoxLayout(popup);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);
    const auto family = EmojiInfo::genderFamily(baseName);
    const auto addRow = [&](const QString& name) {
        const auto tones = EmojiInfo::skinToneVariantsByName(name);
        auto* row = new QHBoxLayout;
        row->setSpacing(2);
        layout->addLayout(row);
        for (int tone = 0; tone < tones.size(); ++tone) {
            const Emoji variant = tones.at(tone);
            auto* option = new CompactPushButton(variant.unicodeString, popup);
            option->setProperty(MenuFeedbackProperty, true);
            option->setObjectName(QStringLiteral("emojiSkinToneOption"));
            option->setFixedSize(EmojiButtonExtent, EmojiButtonExtent);
            option->setFlat(true);
            option->setFont(EmojiDialogSupport::emojiButtonFont(QFont()));
            option->setToolTip(variant.name + QLatin1Char('\n') + EmojiSkinTone::descriptionString[tone]);
            connect(option, &QPushButton::clicked, popup, [this, popup, variant] {
                emit emojiChosen(variant);
                popup->close();
            });
            row->addWidget(option);
        }
    };
    if (family.isEmpty())
        addRow(baseName);
    else
        for (const auto& name : family)
            addRow(name);

    popup->adjustSize();
    const QPoint sourceTop = sourceButton->mapToGlobal(QPoint(
        sourceButton->width() / 2, 0));
    QPoint position(
        sourceTop.x() - popup->width() / 2,
        sourceTop.y() - popup->height() - 4);

    if (QScreen* screen = QApplication::screenAt(sourceTop)) {
        const QRect available = screen->availableGeometry();
        position.setX(qBound(
            available.left(),
            position.x(),
            available.right() - popup->width() + 1));
        if (position.y() < available.top()) {
            position.setY(sourceButton->mapToGlobal(
                QPoint(0, sourceButton->height() + 4)).y());
        }
    }

    popup->move(position);
    popup->show();
    popup->raise();
}

} // namespace Mattermost
