// SPDX-License-Identifier: MIT
#pragma once

#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMenu>
#include <QPointer>
#include <QVBoxLayout>
#include <functional>
#include "application/PostTimeChoice.h"

namespace Mattermost::PostTimeMenu {

inline void populate(QMenu& menu, bool schedule, QObject* receiver,
                     std::function<void(QDateTime)> chosen)
{
    const auto add = [&](const QString& label, const char* choice) {
        menu.addAction(label, receiver, [chosen, choice] {
            chosen(PostTimeChoice::resolve(QString::fromLatin1(choice)));
        });
    };
    if (!schedule) {
        add(QObject::tr("In 30 minutes"), "30m");
        add(QObject::tr("In 1 hour"), "1h");
        add(QObject::tr("In 2 hours"), "2h");
    }
    add(QObject::tr("Tomorrow at 09:00"), "tomorrow");
    if (schedule && QDate::currentDate().dayOfWeek() != 7)
        add(QObject::tr("Monday at 09:00"), "monday");
    menu.addSeparator();
    menu.addAction(QObject::tr("Custom date and time…"), receiver, [receiver, chosen] {
        QPointer<QObject> guard(receiver);
        QDialog dialog; // The virtualized receiver may disappear during exec().
        dialog.setWindowTitle(QObject::tr("Choose date and time"));
        auto* layout = new QVBoxLayout(&dialog);
        auto* time = new QDateTimeEdit(QDateTime::currentDateTime().addSecs(3600), &dialog);
        time->setCalendarPopup(true);
        time->setMinimumDateTime(QDateTime::currentDateTime());
        layout->addWidget(time);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        layout->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted && guard)
            chosen(time->dateTime());
    });
}

} // namespace Mattermost::PostTimeMenu
