// SPDX-License-Identifier: MIT
#include "FirstRun.h"
#include "ApplicationAppearance.h"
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

#if (defined(Q_OS_WIN) || defined(MATTERLEAST_DIRECTORY_PLUGIN)) && __has_include("backend/ActiveDirectory.h")
#include "backend/ActiveDirectory.h"
#define ML_FIRST_RUN_AD
#endif

namespace Mattermost {
namespace {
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
            auto* row = new QLabel;
            row->setWordWrap(true);
            row->setForegroundRole(QPalette::Text);
            row->setTextFormat(Qt::RichText);
            row->setText(QStringLiteral("<b>%1</b> &nbsp; <small>%2</small><br>%3")
                .arg(author.toHtmlEscaped(), time, body.toHtmlEscaped()));
            if (bubbles) {
                QColor fill = own ? colors.chat.outgoing : colors.chat.incoming;
                if (!AppearanceScheme::isManualScheme(effective)) {
                    fill = palette.color(own ? QPalette::Highlight : QPalette::Text);
                    fill.setAlpha(own ? 51 : 14);
                }
                row->setStyleSheet(QStringLiteral("QLabel { background: %1; color: palette(text);"
                                                 " border-radius: 10px; padding: 8px; }")
                                       .arg(fill.name(QColor::HexArgb)));
            }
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
#ifdef ML_FIRST_RUN_AD
    if (auto* directory = ActiveDirectory::get(account.backend())) {
        auto* enable = new QPushButton(QCoreApplication::translate("FirstRun", "Connect to Active Directory"));
        auto* status = paragraph(directory->enabled() ? directory->domain()
            : QCoreApplication::translate("FirstRun", "Use your system sign-in to find your domain controller and connect over LDAPS."));
        fields->addWidget(enable);
        fields->addWidget(status);
        QObject::connect(enable, &QPushButton::clicked, directory, [=] {
            enable->setEnabled(false);
            status->setText(QCoreApplication::translate("FirstRun", "Checking domain…"));
            directory->configure(true, directory->searchable(), directory->mailEnabled(), directory->nameSource());
        });
        QObject::connect(directory, &ActiveDirectory::checked, enable, [=](const QString& result) {
            status->setText(result);
            enable->setEnabled(true);
        });
        QObject::connect(directory, &QObject::destroyed, enable, &QWidget::hide);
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
            title->setText(QCoreApplication::translate("FirstRun", "Corporate settings"));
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
        dismiss(page);
    });
    center(page, card);
    refresh();
    theme->setFocus();
}
} // namespace

void showFirstRun(QStackedWidget& stack, AccountManager& accounts)
{
    if (!accounts.empty() || accounts.invalidCatalog()) return;
    auto* current = stack.currentWidget();
    if (auto* existing = current ? current->findChild<LoginDialog*>() : nullptr) {
        existing->setFocus();
        return;
    }
    auto* page = new QScrollArea;
    page->setFrameShape(QFrame::NoFrame);
    page->setWidgetResizable(true);
    page->setAlignment(Qt::AlignCenter);
    auto* login = new LoginDialog(page);
    login->embed();
    login->setMaximumWidth(login->fontMetrics().height() * 28);
    login->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    center(page, login);
    stack.addWidget(page);
    stack.setCurrentWidget(page);
    login->setFocus();
    QObject::connect(login, &LoginDialog::credentialsReady, &accounts, [&accounts, login](const BackendLoginData& data) {
        accounts.beginNewServerLogin(data, login->displayName());
    });
    QObject::connect(&accounts, &AccountManager::newServerLoginFailed, login, &LoginDialog::retry);
    QObject::connect(&accounts, &AccountManager::accountConnected, login, [page, login](Account* account, Backend*) {
        if (!page->widget() || !page->widget()->isAncestorOf(login)) return;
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
