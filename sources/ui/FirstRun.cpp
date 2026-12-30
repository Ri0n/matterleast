// SPDX-License-Identifier: MIT
#include "FirstRun.h"
#include "ApplicationAppearance.h"
#include "graphics/BubbleSurface.h"
#include "backend/Backend.h"
#include "backend/Account.h"
#include <QCoreApplication>
#include "backend/AccountManager.h"
#include "login/LoginDialog.h"
#include "options/AppearanceScheme.h"
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "WorkProfileEditor.h"

namespace Mattermost {
namespace {
class PreviewBubble final : public QLabel {
public:
    PreviewBubble(bool own, const QColor& fill, QWidget* parent)
        : QLabel(parent), own_(own), fill_(fill)
    {
        setContentsMargins(8, 8, 8, 10);
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            BubbleSurface::drawMessage(painter, rect().adjusted(0, 0, 0, -2),
                own_ != (layoutDirection() == Qt::RightToLeft), fill_, palette().color(QPalette::Text));
        }
        QLabel::paintEvent(event);
    }

private:
    bool own_;
    QColor fill_;
};

class FirstRunPage final : public QScrollArea {};

void center(QScrollArea* page, QWidget* content)
{
    auto* host = new QWidget;
    auto* box = new QVBoxLayout(host);
    box->setSizeConstraint(QLayout::SetMinAndMaxSize);
    box->addWidget(content, 0, Qt::AlignCenter);
    page->setWidget(host);
    host->show();
}

void dismiss(QScrollArea* page)
{
    auto* stack = qobject_cast<QStackedWidget*>(page->parentWidget());
    if (!stack || stack->indexOf(page) < 0) return;
    QObject::disconnect(stack, nullptr, page, nullptr);
    stack->removeWidget(page);
    page->deleteLater();
}

QLabel* paragraph(const QString& text)
{
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

void setup(QScrollArea* page, Account& account)
{
    auto* card = new QWidget;
    card->setMaximumWidth(card->fontMetrics().height() * 34);
    card->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(12);
    auto* title = paragraph(QCoreApplication::translate("FirstRun", "Choose your chat appearance"));
    auto font = title->font();
    font.setBold(true);
    title->setFont(font);
    layout->addWidget(title);
    auto* appearance = new QWidget;
    auto* form = new QFormLayout(appearance);
    form->setContentsMargins(0, 0, 0, 0);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto* theme = new QComboBox;
    theme->setObjectName(QStringLiteral("firstChatTheme"));
    theme->addItem(QCoreApplication::translate("ApplicationSettings", "Modern"), QStringLiteral("modern"));
    theme->addItem(QCoreApplication::translate("ApplicationSettings", "Bubble"), QStringLiteral("bubble"));
    auto* options = MLOptions::instance();
    theme->setCurrentIndex(qMax(0, theme->findData(options->value<QString>(CHAT_THEME))));
    form->addRow(QCoreApplication::translate("ApplicationSettings", "Chat theme"), theme);
    auto* scheme = new QComboBox;
    scheme->setObjectName(QStringLiteral("firstColorScheme"));
    scheme->addItem(QCoreApplication::translate("FirstRun", "Current settings"), QString());
    const auto& catalog = AppearanceCatalog::current();
    for (const auto& id : catalog.ids()) scheme->addItem(catalog.name(id), id);
    form->addRow(QCoreApplication::translate("ApplicationSettings", "Color scheme"), scheme);
    auto* preview = new QFrame;
    preview->setObjectName(QStringLiteral("chatPreview"));
    preview->setFrameShape(QFrame::StyledPanel);
    preview->setAutoFillBackground(true);
    preview->setBackgroundRole(QPalette::Base);
    auto* messages = new QVBoxLayout(preview);
    messages->setSpacing(10);
    form->addRow(preview);
    const auto refresh = [=] {
        const QString id = scheme->currentData().toString();
        const QString effective = id.isEmpty() ? effectiveApplicationColorScheme() : id;
        const auto colors = AppearancePalette::forScheme(effective);
        auto palette = id.isEmpty() ? card->palette() : colors.widgetPalette();
        const auto background = desktopChatBackground(effective, colors);
        if (background.isValid()) palette.setColor(QPalette::Base, background);
        preview->setPalette(palette);
        while (auto* item = messages->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        const bool bubbles = theme->currentData() == QLatin1String("bubble");
        const auto message = [&](bool own, const QString& author, const QString& time, const QString& body) {
            QLabel* row;
            if (bubbles) {
                QColor fill = own ? colors.chat.outgoing : colors.chat.incoming;
                if (!AppearanceScheme::isManualScheme(effective)) {
                    fill = palette.color(own ? QPalette::Highlight : QPalette::Text);
                    fill.setAlpha(own ? 51 : 14);
                }
                row = new PreviewBubble(own, fill, preview);
            } else {
                row = new QLabel(preview);
            }
            row->setPalette(palette);
            row->setWordWrap(true);
            row->setForegroundRole(QPalette::Text);
            row->setTextFormat(Qt::RichText);
            row->setText(QStringLiteral("<b>%1</b> &nbsp; <small>%2</small><br>%3")
                .arg(author.toHtmlEscaped(), time, body.toHtmlEscaped()));
            messages->addWidget(row, 0, bubbles && own ? Qt::AlignRight : Qt::AlignLeft);
        };
        message(false, QCoreApplication::translate("FirstRun", "User A"), QStringLiteral("10:15"), QCoreApplication::translate("FirstRun", "Ready for the call?"));
        message(true, QCoreApplication::translate("FirstRun", "You"), QStringLiteral("10:16"), QCoreApplication::translate("FirstRun", "Yes, joining now."));
    };
    QObject::connect(theme, qOverload<int>(&QComboBox::currentIndexChanged), card, refresh);
    QObject::connect(scheme, qOverload<int>(&QComboBox::currentIndexChanged), card, refresh);
    layout->addWidget(appearance);
    auto* company = new QWidget;
    auto* fields = new QVBoxLayout(company);
    fields->setContentsMargins(0, 0, 0, 0);
    auto* hint = paragraph(QCoreApplication::translate("FirstRun", "Other addresses for %1 (optional). Enter one HTTP or HTTPS URL per line.")
                               .arg(account.record()->serverBaseUrl));
    fields->addWidget(hint);
    auto* mirrors = new QPlainTextEdit;
    mirrors->setObjectName(QStringLiteral("firstMirrors"));
    mirrors->setAccessibleName(hint->text());
    mirrors->setPlainText(account.record()->mirrors.join(QLatin1Char('\n')));
    mirrors->setFixedHeight(card->fontMetrics().lineSpacing() * 4 + 12);
    fields->addWidget(mirrors);
#ifdef MATTERLEAST_HAS_DIRECTORY
    WorkProfileEditor* work = nullptr;
    if (auto* directory = ActiveDirectory::get(account.backend())) {
        work = new WorkProfileEditor(account, *directory, company);
        fields->addWidget(work);
    }
#endif
    auto* error = paragraph({});
    fields->addWidget(error);
    layout->addWidget(company);
    company->hide();
    auto* actions = new QHBoxLayout;
    auto* skip = new QPushButton(QCoreApplication::translate("FirstRun", "Skip"));
    auto* back = new QPushButton(QCoreApplication::translate("FirstRun", "Back"));
    auto* next = new QPushButton(QCoreApplication::translate("FirstRun", "Next"));
    next->setObjectName(QStringLiteral("firstNext"));
    back->hide();
    actions->addWidget(skip);
    actions->addStretch();
    actions->addWidget(back);
    actions->addWidget(next);
    layout->addLayout(actions);
    QObject::connect(skip, &QPushButton::clicked, page, [page] { dismiss(page); });
    QObject::connect(back, &QPushButton::clicked, page, [=] {
        company->hide();
        back->hide();
        title->setText(QCoreApplication::translate("FirstRun", "Choose your chat appearance"));
        next->setText(QCoreApplication::translate("FirstRun", "Next"));
        appearance->show();
        theme->setFocus();
    });
    QObject::connect(next, &QPushButton::clicked, page, [=, owner = QPointer<Account>(&account)] {
        if (!owner || !owner->record()) {
            dismiss(page);
            return;
        }
        if (company->isHidden()) {
            options->setValue(CHAT_THEME, theme->currentData());
            const auto id = scheme->currentData().toString();
            if (!id.isEmpty()) {
                const bool dark = AppearanceScheme::isDarkScheme(id);
                options->setValue(dark ? APPEARANCE_SYSTEM_DARK_SCHEME : APPEARANCE_SYSTEM_LIGHT_SCHEME, id);
                options->setValue(APPEARANCE_DESKTOP_MODE, dark ? QStringLiteral("dark") : QStringLiteral("light"));
            }
            appearance->hide();
            title->setText(QCoreApplication::translate("WorkProfileEditor", "Work profile"));
            next->setText(QCoreApplication::translate("FirstRun", "Finish"));
            back->show();
            company->show();
            mirrors->setFocus();
            return;
        }
        const auto parsed = WorkspaceLayout::parseMirrors(mirrors->toPlainText());
        if (!parsed || !owner->saveServerSettings({}, *parsed)) {
            error->setText(QCoreApplication::translate("FirstRun", "Could not save addresses. Check each URL and try again."));
            mirrors->setFocus();
            return;
        }
#ifdef MATTERLEAST_HAS_DIRECTORY
        if (work) work->save();
#endif
        dismiss(page);
    });
    center(page, card);
    refresh();
    theme->setFocus();
}
} // namespace

bool isFirstRunActive(const QStackedWidget& stack)
{
    return dynamic_cast<FirstRunPage*>(stack.currentWidget()) != nullptr;
}

void showFirstRun(QStackedWidget& stack, AccountManager& accounts)
{
    if (!accounts.empty() || accounts.invalidCatalog()) return;
    auto* current = stack.currentWidget();
    if (auto* existing = current ? current->findChild<LoginDialog*>() : nullptr) {
        if (!existing->editingAccount()) {
            existing->setFocus();
            return;
        }
        // The last configured server was removed. Drop its fields too.
        if (auto* old = dynamic_cast<FirstRunPage*>(current)) dismiss(old);
    }
    auto* page = new FirstRunPage;
    page->setFrameShape(QFrame::NoFrame);
    page->setWidgetResizable(true);
    page->setAlignment(Qt::AlignCenter);
    auto* login = new LoginDialog(page);
    login->setObjectName(QStringLiteral("firstRunLogin"));
    login->configureNewAccount(accounts);
    login->embed();
    login->setMaximumWidth(login->fontMetrics().height() * 28);
    login->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    center(page, login);
    stack.addWidget(page);
    stack.setCurrentWidget(page);
    login->setFocus();
    QObject::connect(login, &QDialog::accepted, page, [page] { dismiss(page); });
    QObject::connect(&accounts, &AccountManager::layoutChanged, login, [page, login, &accounts] {
        auto* item = login->editingAccount();
        if (item && accounts.account(item->id()) != item) dismiss(page);
    });
    QObject::connect(&accounts, &AccountManager::accountConnected, login, [page, login](Account* account, Backend*) {
        if (!page->widget() || !page->widget()->isAncestorOf(login)) return;
        if (login->editingAccount() != account) {
            dismiss(page);
            return;
        }
        auto* old = page->takeWidget();
        old->hide();
        old->deleteLater();
        setup(page, *account);
    });
    QObject::connect(&stack, &QStackedWidget::currentChanged, page, [&stack, page] {
        if (stack.currentWidget() != page) dismiss(page);
    });
}
} // namespace Mattermost
