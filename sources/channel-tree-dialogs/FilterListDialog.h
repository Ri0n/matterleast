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

#pragma once

#include <QDialog>
#include <QDialogButtonBox>
#include "fwd.h"

class QMenu;
class QListWidget;

namespace Ui {
class FilterListDialog;
}

namespace Mattermost {

struct FilterListDialogConfig {
	QString 									title;
	QString 									description;
	QString 									filterLabelText;
	QFlags<QDialogButtonBox::StandardButton>	buttons;
	QString										disabledItemTooltip;
};

class FilterListDialog: public QDialog
{
    Q_OBJECT

public:
    FilterListDialog (QWidget *parent);
    ~FilterListDialog();
public:
    void create (const FilterListDialogConfig& cfg);
private:
    virtual void addContextMenuActions (QMenu& menu, const QVariant& selectedItemData) = 0;
    virtual void setItemCountLabel (uint32_t count) = 0;
protected:
    QListWidget* itemList();
    const QListWidget* itemList() const { return list_; }
    void setListView(QWidget* view);
    void applyFilter(const QString& filter);
    void setClientSideFilteringEnabled(bool enabled)
    {
        clientSideFilteringEnabled = enabled;
    }

    Ui::FilterListDialog *ui;

private:
    QListWidget* list_ = nullptr;
    bool clientSideFilteringEnabled = true;
};

} /* namespace Mattermost */

