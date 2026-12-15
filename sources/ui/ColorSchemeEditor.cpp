// SPDX-License-Identifier: MIT
#include "ColorSchemeEditor.h"
#include "ChatWallpaper.h"
#include "graphics/AppearancePalette.h"
#include "options/AppearanceCatalog.h"
#include "options/ApplicationSettings.h"
#include "settings-form/SettingsForm.h"
#include "Settings.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QPixmap>
#include <QBrush>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>
#include <array>

namespace Mattermost {
namespace {

QString editorTr(const char* text)
{
    return QCoreApplication::translate("ColorSchemeEditor", text);
}

QLabel* label(const QString& text, QWidget* parent)
{
    auto* result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    return result;
}

// The demo uses ordinary Qt controls and the same widgetPalette as the
// application. It has no Account, Backend, storage or network side effects.
class SchemePreview final : public QWidget
{
public:
    explicit SchemePreview(QWidget* parent) : QWidget(parent)
    {
        setAutoFillBackground(true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        header_ = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Development")), this);
        header_->setMargin(8);
        header_->setAutoFillBackground(true);
        layout->addWidget(header_);
        auto* columns = new QHBoxLayout;
        columns->setContentsMargins(0, 0, 0, 0);
        columns->setSpacing(0);
        layout->addLayout(columns, 1);
        sidebar_ = new QListWidget(this);
        sidebar_->setFrameShape(QFrame::NoFrame);
        sidebar_->setFocusPolicy(Qt::NoFocus);
        sidebar_->setSelectionMode(QAbstractItemView::SingleSelection);
        sidebar_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        sidebar_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        sidebar_->addItem(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Channels")));
        sidebar_->addItem(QStringLiteral("# general"));
        sidebar_->addItem(QStringLiteral("# development"));
        sidebar_->addItem(QStringLiteral("# off-topic"));
        sidebar_->addItem(QStringLiteral("Alex"));
        sidebar_->setCurrentRow(2);
        columns->addWidget(sidebar_, 2);
        chat_ = new QWidget(this);
        chat_->setAutoFillBackground(true);
        auto* messages = new QVBoxLayout(chat_);
        messages->setContentsMargins(6, 8, 6, 6);
        messages->setSpacing(6);
        columns->addWidget(chat_, 3);
        incoming_ = bubble(messages, editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Incoming message")), Qt::AlignLeft);
        outgoing_ = bubble(messages, editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Outgoing message")), Qt::AlignRight);
        link_ = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Example link")), chat_);
        link_->setForegroundRole(QPalette::Link);
        auto font = link_->font();
        font.setUnderline(true);
        link_->setFont(font);
        messages->addWidget(link_);
        messages->addStretch(1);
        composer_ = new QLineEdit(chat_);
        composer_->setReadOnly(true);
        composer_->setPlaceholderText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Write a message…")));
        messages->addWidget(composer_);
        setMinimumWidth(260);
    }

    void setAppearance(const AppearancePalette& appearance)
    {
        const auto palette = appearance.widgetPalette();
        setPalette(palette);
        auto headerPalette = palette;
        headerPalette.setColor(QPalette::Window, appearance.header);
        headerPalette.setColor(QPalette::WindowText, appearance.headerText);
        header_->setPalette(headerPalette);
        auto sidebarPalette = palette;
        sidebarPalette.setColor(QPalette::Base, appearance.window);
        sidebar_->setPalette(sidebarPalette);
        sidebar_->item(0)->setForeground(appearance.muted);
        sidebar_->item(3)->setForeground(appearance.muted);
        QPixmap avatar(16, 16);
        avatar.fill(Qt::transparent);
        QPainter avatarPainter(&avatar);
        avatarPainter.setRenderHint(QPainter::Antialiasing);
        avatarPainter.setPen(Qt::NoPen);
        avatarPainter.setBrush(appearance.avatar);
        avatarPainter.drawEllipse(avatar.rect().adjusted(1, 1, -1, -1));
        avatarPainter.end();
        sidebar_->item(4)->setIcon(QIcon(avatar));
        auto chatPalette = palette;
        chatPalette.setColor(QPalette::Window, appearance.chat.background);
        const auto tile = chatWallpaperTile(appearance.text, qRound(appearance.chat.patternOpacity * 255));
        if (!tile.isNull()) {
            QPixmap pattern(tile.size());
            pattern.fill(appearance.chat.background);
            QPainter painter(&pattern);
            painter.drawPixmap(0, 0, tile);
            painter.end();
            chatPalette.setBrush(QPalette::Window, QBrush(pattern));
        }
        chat_->setPalette(chatPalette);
        const auto colorBubble = [&](QLabel* bubble, const QColor& background) {
            auto colors = palette;
            colors.setColor(QPalette::Window, background);
            bubble->setPalette(colors);
        };
        colorBubble(incoming_, appearance.chat.incoming);
        colorBubble(outgoing_, appearance.chat.outgoing);
        composer_->setPalette(palette);
        link_->setPalette(palette);
        update();
    }

private:
    QLabel* bubble(QVBoxLayout* layout, const QString& text, Qt::Alignment alignment)
    {
        auto* result = label(text, chat_);
        result->setAutoFillBackground(true);
        result->setMargin(7);
        result->setWordWrap(true);
        layout->addWidget(result, 0, alignment);
        return result;
    }

    QLabel* header_;
    QListWidget* sidebar_;
    QWidget* chat_;
    QLabel *incoming_, *outgoing_, *link_;
    QLineEdit* composer_;
};

class SchemeEditor final : public QDialog
{
public:
    SchemeEditor(const AppearanceCatalog& catalog, const QString& selected, QWidget* parent)
        : QDialog(parent), catalog_(catalog)
    {
        setWindowTitle(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color scheme editor")));
        auto* layout = new QVBoxLayout(this);
        auto* toolbar = new QHBoxLayout;
        layout->addLayout(toolbar);
        schemes_ = new QComboBox(this);
        schemes_->setObjectName(QStringLiteral("colorSchemeEditorSchemes"));
        schemes_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        schemes_->setMinimumContentsLength(12);
        toolbar->addWidget(schemes_, 1);
        const auto action = [&](const QString& text, auto handler) {
            auto* button = new QPushButton(text, this);
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, this, handler);
            toolbar->addWidget(button);
            return button;
        };
        action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Save as…")), [this] { saveAs(); });
        reset_ = action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Reset")), [this] {
            catalog_.remove(id_);
            refresh(id_);
        });
        remove_ = action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Delete")), [this] {
            catalog_.remove(id_);
            refresh(QStringLiteral("dark"));
        });
        action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Import…")), [this] { importScheme(); });
        action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Export…")), [this] { exportScheme(); });

        auto* columns = new QHBoxLayout;
        layout->addLayout(columns, 1);
        auto* scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* controls = new QWidget(scroll);
        auto* grid = new QGridLayout(controls);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        scroll->setWidget(controls);
        scroll->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
        columns->addWidget(scroll, 1);

        const std::array<QString, 15> names{
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Window")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Surface")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Muted text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Placeholder")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Link")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Divider")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Avatar")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat background")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Incoming")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Outgoing"))
        };
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Interface")), controls), 0, 0, 1, 4);
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat")), controls), 7, 0, 1, 4);
        for (size_t i = 0; i < names.size(); ++i) {
            const int row = int(i / 2) + (i < 12 ? 1 : 2);
            const int col = int(i % 2) * 2;
            auto* button = new QPushButton(controls);
            button->setAutoDefault(false);
            button->setAccessibleName(names[i]);
            button->setFixedWidth(44);
            auto* title = label(names[i], controls);
            title->setBuddy(button);
            grid->addWidget(title, row, col);
            grid->addWidget(button, row, col + 1);
            swatches_[i] = button;
            connect(button, &QPushButton::clicked, this, [this, i, name = names[i]] {
                QColorDialog dialog(*palette_.colorRoles()[i], this);
                dialog.setWindowTitle(name);
                const auto original = *palette_.colorRoles()[i];
                connect(&dialog, &QColorDialog::currentColorChanged, this, [this, i](const QColor& color) {
                    if (!color.isValid()) return;
                    *palette_.colorRoles()[i] = color;
                    updatePreview();
                });
                if (dialog.exec() == QDialog::Accepted) {
                    *palette_.colorRoles()[i] = dialog.selectedColor();
                    store();
                } else {
                    *palette_.colorRoles()[i] = original;
                }
                updatePreview();
            });
        }
        opacity_ = new QSpinBox(controls);
        opacity_->setRange(0, 100);
        opacity_->setSuffix(QStringLiteral("%"));
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Pattern")), controls), 9, 2);
        grid->addWidget(opacity_, 9, 3);
        dark_ = new QCheckBox(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Dark scheme")), controls);
        grid->addWidget(dark_, 10, 0, 1, 4);
        grid->setRowStretch(11, 1);
        connect(opacity_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            palette_.chat.patternOpacity = value / 100.0;
            store();
            updatePreview();
        });
        connect(dark_, &QCheckBox::toggled, this, [this] { store(); });
        auto* previewGroup = new QGroupBox(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Preview")), this);
        auto* previewLayout = new QVBoxLayout(previewGroup);
        preview_ = new SchemePreview(previewGroup);
        previewLayout->addWidget(preview_);
        columns->addWidget(previewGroup, 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(schemes_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
            load(schemes_->currentData().toString());
        });
        refresh(catalog_.contains(selected) ? selected : QStringLiteral("dark"));
        resize(740, 400);
    }

    const AppearanceCatalog& catalog() const { return catalog_; }

private:
    void refresh(const QString& id)
    {
        const QSignalBlocker blocker(schemes_);
        schemes_->clear();
        for (const auto& key : catalog_.ids())
            schemes_->addItem(catalog_.name(key), key);
        schemes_->setCurrentIndex(schemes_->findData(id));
        load(id);
    }

    void load(const QString& id)
    {
        if (!catalog_.contains(id))
            return;
        id_ = id;
        const auto entry = catalog_.entry(id);
        loadedEntry_ = entry;
        palette_ = entry.isEmpty() ? AppearancePalette::builtinForScheme(id) : AppearancePalette::fromEntry(entry);
        const QSignalBlocker opacityBlock(opacity_), darkBlock(dark_);
        opacity_->setValue(qRound(palette_.chat.patternOpacity * 100));
        dark_->setChecked(catalog_.dark(id));
        updatePreview();
    }

    void store()
    {
        if (!catalog_.setEntry(id_, palette_.toEntry(catalog_.name(id_), dark_->isChecked()))) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid scheme or scheme limit reached.")));
            load(id_);
        }
    }

    void updatePreview()
    {
        const auto colors = palette_.colorRoles();
        for (size_t i = 0; i < colors.size(); ++i) {
            QPixmap swatch(24, 14);
            swatch.fill(*colors[i]);
            QPainter painter(&swatch);
            painter.setPen(QColor(Qt::gray));
            painter.drawRect(swatch.rect().adjusted(0, 0, -1, -1));
            painter.end();
            swatches_[i]->setIcon(QIcon(swatch));
            swatches_[i]->setIconSize(swatch.size());
            swatches_[i]->setToolTip(colors[i]->name());
        }
        const bool builtin = AppearanceCatalog::builtinIds().contains(id_);
        reset_->setEnabled(builtin && !catalog_.entry(id_).isEmpty());
        remove_->setEnabled(!builtin);
        preview_->setAppearance(palette_);
    }

    void saveAs()
    {
        bool ok = false;
        const auto name = QInputDialog::getText(this, windowTitle(),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Scheme name")),
            QLineEdit::Normal,
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "%1 copy")).arg(catalog_.name(id_)), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        const auto entry = palette_.toEntry(name, dark_->isChecked());
        // Save As copies the draft rather than also overriding its source.
        const auto previous = catalog_;
        if (loadedEntry_.isEmpty())
            catalog_.remove(id_);
        else
            catalog_.setEntry(id_, loadedEntry_);
        if (!addNew(entry))
            catalog_ = previous;
    }

    bool addNew(const QJsonObject& entry)
    {
        const auto id = QStringLiteral("custom-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!catalog_.setEntry(id, entry)) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid scheme or scheme limit reached.")));
            return false;
        }
        refresh(id);
        return true;
    }

    void importScheme()
    {
        const auto path = QFileDialog::getOpenFileName(this, windowTitle(), {},
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color schemes (*.json)")));
        if (path.isEmpty()) return;
        QFile file(path);
        QJsonObject root;
        if (file.open(QIODevice::ReadOnly) && file.size() <= 1024 * 1024)
            root = QJsonDocument::fromJson(file.read(1024 * 1024 + 1)).object();
        const auto entry = root.value("scheme").toObject();
        if (root.value("version").toInt() != 1 || !AppearanceCatalog::validEntry(entry)) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid color scheme file.")));
            return;
        }
        addNew(entry);
    }

    void exportScheme()
    {
        const auto path = QFileDialog::getSaveFileName(this, windowTitle(), {},
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color schemes (*.json)")));
        if (path.isEmpty()) return;
        QSaveFile file(path);
        const auto bytes = QJsonDocument(QJsonObject{{"version", 1},
            {"scheme", palette_.toEntry(catalog_.name(id_), dark_->isChecked())}}).toJson();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Could not export color scheme.")));
    }

    AppearanceCatalog catalog_;
    AppearancePalette palette_{};
    QString id_;
    QJsonObject loadedEntry_;
    QComboBox* schemes_;
    QPushButton *reset_, *remove_;
    QSpinBox* opacity_;
    QCheckBox* dark_;
    SchemePreview* preview_;
    std::array<QPushButton*, 15> swatches_{};
};

} // namespace

void editColorSchemes(SettingsForm::Form& form, QWidget* parent)
{
    const auto selected = form.values().value(APPEARANCE_SCHEME).toString();
    const auto original = AppearanceCatalog::current();
    SchemeEditor editor(original, selected, parent);
    if (editor.exec() != QDialog::Accepted)
        return;
    const auto& catalog = editor.catalog();
    if (catalog.toJson() == original.toJson())
        return;
    if (!form.updateChoices(applicationSchemeChoices(catalog, true),
            {{APPEARANCE_CUSTOM_SCHEMES, catalog.toJson()}})) {
        QMessageBox::warning(parent, editor.windowTitle(),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Could not save color schemes.")));
    }
}

} // namespace Mattermost
