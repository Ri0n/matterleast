// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from Psi src/avcall/screensharecapture.cpp (GPL-2.0-or-later).
// Use the actual PsiMedia source/permission context, without its RTP provider.
#include "ScreenSharePicker.h"
#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

ScreenSharePicker::ScreenSharePicker(QObject* parent) : QObject(parent), backend_(this)
{
    connect(&backend_, &PsiMedia::GstScreenCaptureContext::sourcesAvailable,
            this, &ScreenSharePicker::showSources);
    connect(&backend_, &PsiMedia::GstScreenCaptureContext::ready, this,
            [this](const QString& id, const QString&) {
        if (!selecting_) return;
        selecting_ = false;
        active_ = true;
        // Keep the context alive for the complete capture lifetime.
        emit ready(id);
        emit selectingChanged();
    });
    connect(&backend_, &PsiMedia::GstScreenCaptureContext::stopped, this, &ScreenSharePicker::finish);
    connect(&backend_, &PsiMedia::GstScreenCaptureContext::failed, this,
            [this](const QString& reason) { finish(); emit failed(reason); });
}

ScreenSharePicker::~ScreenSharePicker() { stop(); }
bool ScreenSharePicker::available() { return PsiMedia::GstScreenCaptureContext::available(); }

void ScreenSharePicker::select(QWidget* parent)
{
    stop();
    parent_ = parent;
    selecting_ = true;
    emit selectingChanged();
    backend_.startSelection();
}

void ScreenSharePicker::stop()
{
    backend_.stop();
    if (selecting_ || active_) finish();
}

void ScreenSharePicker::finish()
{
    ++generation_;
    const bool wasActive = std::exchange(active_, false);
    const bool wasSelecting = std::exchange(selecting_, false);
    if (picker_) {
        auto* dialog = picker_.data();
        picker_.clear();
        dialog->disconnect(this);
        dialog->reject();
    }
    // Direct signal: consumers quiesce the media worker before the portal
    // releases its session. The source itself retains the descriptor lease.
    if (wasActive) emit stopped();
    if (wasSelecting) emit selectingChanged();
}

void ScreenSharePicker::showSources()
{
    if (!selecting_ || picker_) return;
    auto* dialog = new QDialog(parent_);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("callsScreenPicker"));
    dialog->setWindowTitle(tr("Choose what to share"));
    dialog->resize(760, 510);
    picker_ = dialog;
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(new QLabel(tr("Share a display or a single window"), dialog));
    auto* tabs = new QTabWidget(dialog);
    layout->addWidget(tabs, 1);
    auto* displays = new QListWidget(tabs);
    auto* windows = new QListWidget(tabs);
    const auto sources = backend_.sources();
    const bool previews = std::any_of(sources.cbegin(), sources.cend(),
        [](const auto& source) { return !source.thumbnail.isEmpty(); });
    for (auto* list : {displays, windows}) {
        if (previews) {
            list->setViewMode(QListView::IconMode);
            list->setIconSize(QSize(210, 125));
            list->setGridSize(QSize(230, 165));
            list->setResizeMode(QListView::Adjust);
            list->setMovement(QListView::Static);
            list->setSpacing(8);
        }
    }
    tabs->addTab(displays, tr("Displays"));
    tabs->addTab(windows, tr("Windows"));
    for (const auto& source : sources) {
        auto* list = source.kind == PsiMedia::PScreenCaptureSource::Display ? displays : windows;
        QPixmap preview;
        preview.loadFromData(source.thumbnail, "PNG");
        auto* item = new QListWidgetItem(QIcon(preview), source.label, list);
        item->setData(Qt::UserRole, source.id);
        item->setToolTip(source.label.toHtmlEscaped());
    }
    tabs->setTabEnabled(0, displays->count() > 0);
    tabs->setTabEnabled(1, windows->count() > 0);
    if (!displays->count()) tabs->setCurrentIndex(1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Share"));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    layout->addWidget(buttons);
    const auto update = [tabs, buttons] {
        auto* list = qobject_cast<QListWidget*>(tabs->currentWidget());
        buttons->button(QDialogButtonBox::Ok)->setEnabled(list && list->currentItem());
    };
    for (auto* list : {displays, windows}) {
        connect(list, &QListWidget::itemSelectionChanged, dialog, update);
        connect(list, &QListWidget::itemDoubleClicked, dialog, [dialog] { dialog->accept(); });
    }
    connect(tabs, &QTabWidget::currentChanged, dialog, update);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    const auto generation = generation_;
    connect(dialog, &QDialog::accepted, this, [this, tabs, generation] {
        if (generation != generation_) return;
        picker_.clear();
        auto* list = qobject_cast<QListWidget*>(tabs->currentWidget());
        auto* item = list ? list->currentItem() : nullptr;
        if (item) backend_.choose(item->data(Qt::UserRole).toString());
        else stop();
    });
    connect(dialog, &QDialog::rejected, this, [this, generation] {
        if (generation != generation_) return;
        picker_.clear();
        stop();
    });
    dialog->show();
}
