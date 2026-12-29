// SPDX-License-Identifier: MIT
#include "WorkProfileEditor.h"
#ifdef MATTERLEAST_HAS_DIRECTORY
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/DirectoryPolicy.h"
#include "backend/types/BackendUser.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace Mattermost {
namespace {
QLabel* paragraph(const QString& text)
{
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}
}

WorkProfileEditor::WorkProfileEditor(Account& account, ActiveDirectory& service, QWidget* parent)
    : QWidget(parent), directory(&service)
{
    auto* session = account.backend();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    const auto intro = tr("Looking up colleagues for @%1 on %2 requires a Kerberos ticket. "
                          "You can use krb5-auth-dialog to obtain and renew it. Names change only on this device.");
#else
    const auto intro = tr("Use your system sign-in to look up colleagues for @%1 on %2. "
                          "Names change only on this device.");
#endif
    layout->addWidget(paragraph(intro.arg(session->getLoginUser().username, session->serverDomain())));
    auto* toggle = new QPushButton;
    toggle->setAutoDefault(false);
    auto* status = paragraph({});
    layout->addWidget(toggle, 0, Qt::AlignLeft);
    layout->addWidget(status);
    auto* fields = new QFormLayout;
    fields->setRowWrapPolicy(QFormLayout::WrapLongRows);
    source = new QComboBox;
    source->setObjectName(QStringLiteral("workNameSource"));
    source->addItem(tr("Automatic"), int(DirectoryPolicy::Automatic));
    source->addItem(tr("Display name"), int(DirectoryPolicy::Display));
    source->addItem(tr("Russian full name from description"), int(DirectoryPolicy::Russian));
    source->addItem(tr("Common name"), int(DirectoryPolicy::Common));
    source->setCurrentIndex(qMax(0, source->findData(service.nameSource())));
    fields->addRow(tr("Name source"), source);
    format = new QComboBox;
    format->setObjectName(QStringLiteral("workNameFormat"));
    format->addItems({tr("Surname Given name Patronymic"), tr("Surname Given name"),
                      tr("Given name Surname"), tr("Surname G. P.")});
    format->setCurrentIndex(qBound(0, service.nameFormat(), format->count() - 1));
    fields->addRow(tr("Russian names in chats"), format);
    layout->addLayout(fields);
    auto* sample = paragraph({});
    sample->setObjectName(QStringLiteral("workNamePreview"));
    layout->addWidget(sample);
    layout->addWidget(paragraph(tr("Automatic uses the Russian full name when available, then the display name or common name. "
                                  "Profiles keep the full name.")));
    const auto preview = [this, sample] {
        if (!directory) return;
        const int id = source->currentData().toInt();
        const bool usePersonal = id == DirectoryPolicy::Automatic || id == DirectoryPolicy::Russian;
        format->setEnabled(usePersonal);
        auto name = directory->preview(id, format->currentIndex());
        if (name.isEmpty() && usePersonal)
            name = DirectoryPolicy::formatName(QStringLiteral("Фамилия Имя Отчество"), {}, {},
                                               id, format->currentIndex());
        sample->setText(name.isEmpty() ? QString() : tr("Preview: %1").arg(name));
        sample->setVisible(!name.isEmpty());
    };
    for (auto* combo : {source, format})
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, preview] {
            dirty = true;
            preview();
        });
    mail = new QCheckBox(tr("Try work email if login lookup fails"));
    mail->setToolTip(tr("Sends a colleague’s work email to the directory only if the login has no match."));
    mail->setChecked(service.mailEnabled());
    search = new QCheckBox(tr("Search the directory when starting a chat"));
    search->setChecked(service.searchEnabled());
    for (auto* option : {mail, search}) {
        layout->addWidget(option);
        connect(option, &QCheckBox::toggled, this, [this] { dirty = true; });
    }
    auto* note = paragraph(tr("Search sends typed names to your directory and up to 10 matching logins "
                             "to this server. Use the Russian name source for search only if description is indexed."));
    layout->addWidget(note);
    connect(search, &QCheckBox::toggled, note, &QWidget::setVisible);
    note->setVisible(search->isChecked());
    const auto refresh = [this, status, toggle, preview](const QString& result) {
        if (!directory) return;
        toggle->setText(directory->enabled() ? tr("Disconnect directory") : tr("Connect directory"));
        toggle->setEnabled(true);
        status->setText(result);
        status->setVisible(!result.isEmpty());
        preview();
    };
    connect(toggle, &QPushButton::clicked, this, [this, toggle, status] {
        if (!directory) return;
        toggle->setEnabled(false);
        status->setText(tr("Checking your domain account…"));
        status->show();
        directory->setConnected(!directory->enabled());
    });
    connect(&service, &ActiveDirectory::checked, this, refresh);
    connect(session, &Backend::sessionEnding, this, [this] { directory.clear(); setEnabled(false); });
    connect(&service, &QObject::destroyed, this, [this] { setEnabled(false); });
    refresh(service.domain());
}

void WorkProfileEditor::save()
{
    if (directory && dirty) {
        directory->setPreferences(source->currentData().toInt(), format->currentIndex(),
                                  search->isChecked(), mail->isChecked());
        dirty = false;
    }
}

QWidget* WorkProfileEditor::settingsPage(const QList<Account*>& accounts, QDialog* dialog)
{
    auto* page = new QWidget(dialog);
    auto* layout = new QVBoxLayout(page);
    auto* selector = new QComboBox;
    selector->setAccessibleName(tr("Server"));
    layout->addWidget(selector);
    auto* editors = new QStackedWidget;
    layout->addWidget(editors);
    layout->addStretch();
    for (auto* account : accounts) {
        auto* service = account ? ActiveDirectory::get(account->backend()) : nullptr;
        if (!service || !account->record()) continue;
        const auto* record = account->record();
        selector->addItem(QStringLiteral("%1 · %2 · %3").arg(record->name, record->loginName, record->serverBaseUrl));
        auto* editor = new WorkProfileEditor(*account, *service, editors);
        editors->addWidget(editor);
        connect(dialog, &QDialog::accepted, editor, &WorkProfileEditor::save);
    }
    if (!editors->count()) {
        delete page;
        return nullptr;
    }
    selector->setVisible(selector->count() > 1);
    connect(selector, qOverload<int>(&QComboBox::currentIndexChanged), editors, &QStackedWidget::setCurrentIndex);
    return page;
}

void WorkProfileEditor::open(Account& account, QWidget* parent)
{
    auto* service = ActiveDirectory::get(account.backend());
    if (!service) return;
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Work profile"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* editor = new WorkProfileEditor(account, *service, scroll);
    scroll->setWidget(editor);
    layout->addWidget(scroll);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(account.backend(), &Backend::sessionEnding, &dialog, &QDialog::reject);
    connect(&dialog, &QDialog::accepted, editor, &WorkProfileEditor::save);
    dialog.resize(480, 490);
    dialog.exec();
}
}
#endif
