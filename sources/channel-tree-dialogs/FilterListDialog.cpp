/**
 * Copyright 2021, 2022 Lyubomir Filipov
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
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "FilterListDialog.h"

#include <QListWidget>
#include "DirectoryListWidgets.h"
#include <QMenu>
#include "ui_FilterListDialog.h"

namespace Mattermost {

FilterListDialog::FilterListDialog (QWidget* parent)
:QDialog(parent)
,ui(new Ui::FilterListDialog)
{
	ui->setupUi(this);


	connect (ui->filterLineEdit, &QLineEdit::textEdited, this, &FilterListDialog::applyFilter);
	setAttribute (Qt::WA_DeleteOnClose);
}

FilterListDialog::~FilterListDialog()
{
    delete ui;
}

void FilterListDialog::create (const FilterListDialogConfig& cfg)
{
	setWindowTitle (cfg.title);
	ui->selectUserLabel->setTextFormat(Qt::PlainText);
    ui->selectUserLabel->setText(cfg.description);
    ui->selectUserLabel->setVisible(!cfg.description.isEmpty());
	ui->filterUsersLabel->setText(cfg.filterLabelText);
    ui->filterLineEdit->setClearButtonEnabled(true);

	if (cfg.buttons != 0) {
		ui->buttonBox->setStandardButtons (cfg.buttons);
	}
}

void FilterListDialog::setListView(QWidget* view)
{
    ui->listLayout->addWidget(view);
}

QListWidget* FilterListDialog::itemList()
{
    if (list_) return list_;
    list_ = new QListWidget(ui->listHost);
    list_->setObjectName(QStringLiteral("listWidget"));
    list_->setUniformItemSizes(true);
    list_->setItemDelegate(new DirectoryItemDelegate(list_));
    list_->setMouseTracking(true);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    setListView(list_);
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        auto* item = list_->itemAt(pos);
        if (!item) return;
        QMenu menu(this);
        addContextMenuActions(menu, item->data(Qt::UserRole));
        if (!menu.isEmpty()) menu.exec(list_->viewport()->mapToGlobal(pos));
    });
    return list_;
}

void FilterListDialog::applyFilter(const QString& text)
{
    if (!clientSideFilteringEnabled || !list_) return;
    uint32_t count = 0;
    for (int row = 0; row < list_->count(); ++row) {
        auto* item = list_->item(row);
        const bool visible = item->text().contains(text, Qt::CaseInsensitive)
            || item->data(DirectoryMetaRole).toString().contains(text, Qt::CaseInsensitive);
        item->setHidden(!visible);
        if (visible) ++count;
    }
    setItemCountLabel(count);
}

} // namespace Mattermost
