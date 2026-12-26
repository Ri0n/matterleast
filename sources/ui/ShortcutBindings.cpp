// SPDX-License-Identifier: MIT
#include "ShortcutBindings.h"
#include "navigation/VimOptions.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace Mattermost::Shortcuts {

QString conflict(const QVector<QKeySequence>& keys)
{
    Q_ASSERT(keys.size() == Count);
    for (int i = 0; i < Count; ++i) {
        const auto& key = keys[i];
        if (key.isEmpty()) continue;
        const auto name = title(commands[i].title);
        if (key.count() != 1)
            return title(QT_TRANSLATE_NOOP("Shortcuts", "Enter one key combination for %1.")).arg(name);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const int chord = key[0].toCombined();
#else
        const int chord = key[0];
#endif
        const int code = chord & ~int(Qt::KeyboardModifierMask);
        if (!(chord & int(Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && (code < Qt::Key_F1 || code > Qt::Key_F35))
            return title(QT_TRANSLATE_NOOP("Shortcuts", "Use a modifier or a function key for %1.")).arg(name);
        const auto clash = [&](const QString& other) {
            return title(QT_TRANSLATE_NOOP("Shortcuts", "%1 conflicts with %2.")).arg(name, other);
        };
        for (int j = 0; j < i; ++j)
            if (key == keys[j]) return clash(title(commands[j].title));
        for (auto standard : {QKeySequence::Copy, QKeySequence::Paste, QKeySequence::Cut,
                              QKeySequence::Undo, QKeySequence::Redo, QKeySequence::SelectAll,
                              QKeySequence::Back, QKeySequence::Forward}) {
            if (QKeySequence::keyBindings(standard).contains(key))
                return clash(title(QT_TRANSLATE_NOOP("Shortcuts", "Standard editing or navigation shortcut")));
        }
    }
    return {};
}

QWidget* makePage(QWidget* parent, QVector<QKeySequenceEdit*>* editors)
{
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    if (editors) {
        auto* reset = new QPushButton(title(QT_TRANSLATE_NOOP("Shortcuts", "Reset to defaults")), page);
        reset->setAutoDefault(false);
        layout->addWidget(reset, 0, Qt::AlignRight);
        QObject::connect(reset, &QPushButton::clicked, page, [editors] {
            for (int i = 0; i < Count; ++i)
                editors->at(i)->setKeySequence(QKeySequence::fromString(
                    QString::fromLatin1(commands[i].desktopDefault), QKeySequence::PortableText));
        });
    }
    QFormLayout* form = nullptr;
    QString group;
    for (int i = 0; i < Count; ++i) {
        const auto& entry = commands[i];
        if (group != title(entry.group)) {
            group = title(entry.group);
            auto* box = new QGroupBox(group, page);
            layout->addWidget(box);
            form = new QFormLayout(box);
            form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        }
        const auto key = sequence(Command(i));
        const auto name = title(entry.title);
        if (editors) {
            auto* row = new QHBoxLayout;
            auto* edit = new QKeySequenceEdit(key, page);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
            edit->setMaximumSequenceLength(1);
#endif
            edit->setObjectName(QStringLiteral("shortcutEdit") + QString::fromLatin1(entry.id));
            edit->setAccessibleName(name);
            editors->append(edit);
            row->addWidget(edit, 1);
            auto* clear = new QPushButton(title(QT_TRANSLATE_NOOP("Shortcuts", "Clear")), page);
            clear->setAutoDefault(false);
            QObject::connect(clear, &QPushButton::clicked, edit, &QKeySequenceEdit::clear);
            row->addWidget(clear);
            form->addRow(name, row);
        } else if (!key.isEmpty()) {
            form->addRow(name, new QLabel(key.toString(QKeySequence::NativeText), page));
        }
        if (i == Hints && (editors || !key.isEmpty())) {
            auto* note = new QLabel(title(QT_TRANSLATE_NOOP("Shortcuts", "Type a label to open a link. Esc cancels.")), page);
            note->setWordWrap(true);
            form->addRow(note);
        }
    }
    if (!editors && VimOptions::enabled()->value().toBool()) {
        auto* box = new QGroupBox(QCoreApplication::translate("Mattermost::SettingsWindow", "Vim mode"), page);
        auto* commandsLayout = new QFormLayout(box);
        commandsLayout->setRowWrapPolicy(QFormLayout::WrapLongRows);
        for (int i = 0; i < VimOptions::Count; ++i) {
            const auto key = VimOptions::binding(i);
            if (!key.isEmpty())
                commandsLayout->addRow(VimOptions::title(i), new QLabel(key.toString(QKeySequence::NativeText), box));
        }
        commandsLayout->addRow(VimOptions::modifierTitle(),
            new QLabel(VimOptions::modifierName(VimOptions::modifier()), box));
        layout->addWidget(box);
    }
    layout->addStretch();
    return page;
}

void showHelp(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title(commands[Help].title));
    auto* layout = new QVBoxLayout(&dialog);
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    scroll->setWidget(makePage(scroll, nullptr));
    layout->addWidget(scroll);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QObject::connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(close);
    dialog.resize(560, 600);
    dialog.exec();
}

} // namespace Mattermost::Shortcuts
