#include "CreateChannelDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QTextEdit>
#include <QVBoxLayout>

#include "backend/ChannelNamePolicy.h"
#include "backend/types/BackendTeam.h"

namespace Mattermost {

CreateChannelDialog::CreateChannelDialog(const BackendTeam& team, QWidget* parent)
    : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Create channel - %1").arg(team.display_name));
    resize(460, 300);

    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;

    displayNameEdit = new QLineEdit(this);
    displayNameEdit->setPlaceholderText(tr("Channel name"));
    form->addRow(tr("Display name:"), displayNameEdit);

    channelNameEdit = new QLineEdit(this);
    channelNameEdit->setPlaceholderText(tr("channel-name"));
    channelNameEdit->setToolTip(
        tr("URL name: lowercase letters, numbers, '-' and '_'"));
    form->addRow(tr("URL name:"), channelNameEdit);

    typeCombo = new QComboBox(this);
    typeCombo->addItem(tr("Public"), QStringLiteral("O"));
    typeCombo->addItem(tr("Private"), QStringLiteral("P"));
    form->addRow(tr("Type:"), typeCombo);

    purposeEdit = new QTextEdit(this);
    purposeEdit->setAcceptRichText(false);
    purposeEdit->setPlaceholderText(tr("Optional short description"));
    purposeEdit->setMaximumHeight(90);
    form->addRow(tr("Purpose:"), purposeEdit);

    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted,
            this, &CreateChannelDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected,
            this, &QDialog::reject);

    connect(channelNameEdit, &QLineEdit::textEdited, this,
            [this] { channelNameEdited = true; });
    connect(displayNameEdit, &QLineEdit::textChanged, this,
            [this] {
        if (!channelNameEdited) {
            updateGeneratedName();
        }
    });
}

void CreateChannelDialog::updateGeneratedName()
{
    channelNameEdit->setText(generatedChannelName(displayNameEdit->text()));
}

QString CreateChannelDialog::channelName() const
{
    return channelNameEdit->text().trimmed();
}

QString CreateChannelDialog::displayName() const
{
    return displayNameEdit->text().trimmed();
}

QString CreateChannelDialog::purpose() const
{
    return purposeEdit->toPlainText().trimmed();
}

bool CreateChannelDialog::isPrivateChannel() const
{
    return typeCombo->currentData().toString() == QStringLiteral("P");
}

void CreateChannelDialog::accept()
{
    if (!validChannelDisplayName(displayName())) {
        QMessageBox::warning(this, tr("Create channel"),
                             tr("Display name cannot be empty."));
        displayNameEdit->setFocus();
        return;
    }

    if (!validChannelUrlName(channelName())) {
        QMessageBox::warning(
            this, tr("Create channel"),
            tr("URL name must contain only lowercase letters, numbers, '-' "
               "or '_', start with a letter or number, and be at most 64 "
               "characters long."));
        channelNameEdit->setFocus();
        channelNameEdit->selectAll();
        return;
    }

    QDialog::accept();
}

} // namespace Mattermost
