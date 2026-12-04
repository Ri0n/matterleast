/**
 * @file ServerDialog.cpp
 * @brief Native renderer for Mattermost interactive dialogs.
 */

#include "ServerDialog.h"

#include <utility>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDateEdit>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QStringList>
#include <QVariant>
#include <QVBoxLayout>

#include "backend/Backend.h"
#include "backend/ServerDialogSubmission.h"

namespace Mattermost {
namespace {

constexpr int FieldMinimumWidth = 320;
constexpr int TextAreaMinimumWidth = 360;
constexpr int TextAreaMinimumHeight = 100;
constexpr int ListMinimumHeight = 120;

QLabel* makeHelpLabel(const QString& text, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QString displayName(const QJsonObject& element)
{
    const QString name = element.value(QStringLiteral("display_name")).toString();
    return name.isEmpty() ? element.value(QStringLiteral("name")).toString() : name;
}


} // namespace

ServerDialog::ServerDialog(Backend& backend,
                           const QJsonObject& dialog,
                           const QString& url,
                           const QString& channelId,
                           const QString& teamId,
                           QWidget* parent)
    : QDialog(parent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowModality(Qt::WindowModal);
    setWindowTitle(dialog.value(QStringLiteral("title")).toString());

    auto* layout = new QVBoxLayout(this);
    model_.open(backend, dialog, url, channelId, teamId);
    const QString introduction = dialog.value(QStringLiteral("introduction_text")).toString();
    if (!introduction.isEmpty()) {
        auto* introLabel = makeHelpLabel(introduction, this);
        layout->addWidget(introLabel);
    }

    fieldsLayout_ = new QVBoxLayout;
    layout->addLayout(fieldsLayout_);
    const QJsonArray elements = dialog.value(QStringLiteral("elements")).toArray();
    for (const QJsonValue& value : elements) {
        if (value.isObject()) {
            addElement(value.toObject(), fieldsLayout_);
        }
    }

    errorLabel_ = new QLabel(this);
    errorLabel_->setTextFormat(Qt::PlainText);
    errorLabel_->setWordWrap(true);
    errorLabel_->setVisible(false);
    layout->addWidget(errorLabel_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton* submitButton = buttons->addButton(
        dialog.value(QStringLiteral("submit_label")).toString(QStringLiteral("Submit")),
        QDialogButtonBox::AcceptRole);
    submitButton->setEnabled(model_.active() && model_.supported());
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &ServerDialog::submit);
    connect(buttons, &QDialogButtonBox::rejected, this, &ServerDialog::reject);
    connect(&model_, &InteractiveDialogModel::changed, this, [this, buttons, submitButton] {
        submitButton->setEnabled(model_.active() && model_.supported() && !model_.busy());
        buttons->button(QDialogButtonBox::Cancel)->setEnabled(!model_.busy());
        for (int i = 0; i < fieldsLayout_->count(); ++i)
            if (auto* widget = fieldsLayout_->itemAt(i)->widget())
                widget->setEnabled(!model_.busy());
    });
    connect(&model_, &InteractiveDialogModel::failed, this,
        [this](const QString&, const QString& error) { showValidationError(error); });
    connect(&model_, &InteractiveDialogModel::closed, this,
        [this](const QString&, bool accepted) { done(accepted ? QDialog::Accepted : QDialog::Rejected); });

    // Let confirmation dialogs stay compact, while dialogs containing actual
    // controls keep enough horizontal room to make text entry comfortable.
    if (!elements.isEmpty()) {
        setMinimumWidth(TextAreaMinimumWidth);
    }
    adjustSize();
}

void ServerDialog::addElement(const QJsonObject& element, QVBoxLayout* layout)
{
    const QString type = element.value(QStringLiteral("type")).toString();
    const QString labelText = displayName(element);
    const QString helpText = element.value(QStringLiteral("help_text")).toString();
    const QString placeholder = element.value(QStringLiteral("placeholder")).toString();
    const bool optional = element.value(QStringLiteral("optional")).toBool(false);
    const int maxLength = element.value(QStringLiteral("max_length")).toInt(0);

    auto* group = new QGroupBox(labelText, this);
    auto* groupLayout = new QVBoxLayout(group);

    FieldBinding binding;

    if (type == QStringLiteral("text")) {
        auto* edit = new QLineEdit(group);
        edit->setMinimumWidth(FieldMinimumWidth);
        edit->setText(serverDialogDefaultText(element.value(QStringLiteral("default"))));
        edit->setPlaceholderText(placeholder);
        if (maxLength > 0) {
            edit->setMaxLength(maxLength);
        }
        const QString subtype = element.value(QStringLiteral("subtype")).toString();
        if (subtype == QStringLiteral("password")) {
            edit->setEchoMode(QLineEdit::Password);
        }
        groupLayout->addWidget(edit);
        binding = [edit] {
            return QJsonValue(edit->text());
        };
    } else if (type == QStringLiteral("textarea")) {
        auto* edit = new QPlainTextEdit(group);
        edit->setMinimumSize(TextAreaMinimumWidth, TextAreaMinimumHeight);
        edit->setPlainText(serverDialogDefaultText(element.value(QStringLiteral("default"))));
        edit->setPlaceholderText(placeholder);
        groupLayout->addWidget(edit);
        binding = [edit] {
            return QJsonValue(edit->toPlainText());
        };
    } else if (type == QStringLiteral("bool")) {
        auto* check = new QCheckBox(placeholder, group);
        check->setChecked(serverDialogDefaultBool(element.value(QStringLiteral("default"))));
        groupLayout->addWidget(check);
        binding = [check] {
            return QJsonValue(check->isChecked());
        };
    } else if (type == QStringLiteral("radio")) {
        auto* buttons = new QButtonGroup(group);
        const int initial = serverDialogInitialChoice(element);
        const QJsonArray options = element.value(QStringLiteral("options")).toArray();
        for (int i = 0; i < options.size(); ++i) {
            const auto optionValue = options.at(i);
            const QJsonObject option = optionValue.toObject();
            auto* radio = new QRadioButton(option.value(QStringLiteral("text")).toString(), group);
            const QString value = option.value(QStringLiteral("value")).toVariant().toString();
            radio->setProperty("dialogValue", value);
            buttons->addButton(radio);
            groupLayout->addWidget(radio);
            if (i == initial)
                radio->setChecked(true);
        }
        binding = [buttons] {
            if (QAbstractButton* checked = buttons->checkedButton()) {
                return QJsonValue(checked->property("dialogValue").toString());
            }
            return QJsonValue();
        };
    } else if (type == QStringLiteral("select")
               && element.value(QStringLiteral("data_source")).toString().isEmpty()) {
        const bool multiselect = element.value(QStringLiteral("multiselect")).toBool(false);
        const QJsonArray options = element.value(QStringLiteral("options")).toArray();
        if (multiselect) {
            auto* list = new QListWidget(group);
            list->setMinimumSize(FieldMinimumWidth, ListMinimumHeight);
            list->setSelectionMode(QAbstractItemView::MultiSelection);
            const QStringList defaults = serverDialogMultiDefaults(element);
            for (const QJsonValue& optionValue : options) {
                const QJsonObject option = optionValue.toObject();
                const QString value = option.value(QStringLiteral("value")).toVariant().toString();
                auto* item = new QListWidgetItem(option.value(QStringLiteral("text")).toString(), list);
                item->setData(Qt::UserRole, value);
                item->setSelected(defaults.contains(value));
            }
            groupLayout->addWidget(list);
            binding = [list] {
                QJsonArray values;
                for (QListWidgetItem* item : list->selectedItems()) {
                    values.append(item->data(Qt::UserRole).toString());
                }
                return QJsonValue(values);
            };
        } else {
            auto* combo = new QComboBox(group);
            combo->setMinimumWidth(FieldMinimumWidth);
            if (optional) {
                combo->addItem(placeholder, QVariant());
            }
            for (const QJsonValue& optionValue : options) {
                const QJsonObject option = optionValue.toObject();
                const QString value = option.value(QStringLiteral("value")).toVariant().toString();
                combo->addItem(option.value(QStringLiteral("text")).toString(), value);
            }
            const int initial = serverDialogInitialChoice(element);
            combo->setCurrentIndex(initial < 0 ? (optional ? 0 : -1) : initial + (optional ? 1 : 0));
            groupLayout->addWidget(combo);
            binding = [combo] {
                const QVariant value = combo->currentData();
                return value.isValid() ? QJsonValue(value.toString()) : QJsonValue();
            };
        }
    } else if (type == QStringLiteral("date")) {
        auto* edit = new QDateEdit(group);
        edit->setMinimumWidth(FieldMinimumWidth);
        edit->setCalendarPopup(true);
        edit->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
        const QDate value = QDate::fromString(
            serverDialogDefaultText(element.value(QStringLiteral("default"))), Qt::ISODate);
        if (value.isValid()) {
            edit->setDate(value);
        }
        groupLayout->addWidget(edit);
        binding = [edit] {
            return QJsonValue(edit->date().toString(Qt::ISODate));
        };
    } else if (type == QStringLiteral("datetime")) {
        auto* edit = new QDateTimeEdit(group);
        edit->setMinimumWidth(FieldMinimumWidth);
        edit->setCalendarPopup(true);
        edit->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
        const QDateTime value = QDateTime::fromString(
            serverDialogDefaultText(element.value(QStringLiteral("default"))), Qt::ISODate);
        if (value.isValid()) {
            edit->setDateTime(value);
        }
        groupLayout->addWidget(edit);
        binding = [edit] {
            return QJsonValue(edit->dateTime().toString(Qt::ISODate));
        };
    } else {
        auto* unsupported = makeHelpLabel(
            tr("Unsupported interactive dialog field type: %1").arg(type), group);
        groupLayout->addWidget(unsupported);
    }

    if (!helpText.isEmpty()) {
        groupLayout->addWidget(makeHelpLabel(helpText, group));
    }

    layout->addWidget(group);
    if (binding) {
        fields_.push_back(std::move(binding));
    }
}

void ServerDialog::submit()
{
    errorLabel_->hide();
    QVariantList values;
    for (const auto& field : fields_)
        values.append(field().toVariant());
    model_.submit(model_.token(), values);
}

void ServerDialog::reject()
{
    if (model_.busy())
        return;
    if (model_.active())
        model_.cancel(model_.token());
    else
        QDialog::reject();
}

void ServerDialog::showValidationError(const QString& message)
{
    errorLabel_->setText(message);
    errorLabel_->setVisible(true);
}

} // namespace Mattermost
