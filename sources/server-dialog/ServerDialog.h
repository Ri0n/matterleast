/**
 * @file ServerDialog.h
 * @brief Native renderer for Mattermost interactive dialogs.
 */

#pragma once

#include <functional>

#include <QDialog>
#include <QJsonObject>
#include <QJsonValue>
#include <QVector>
#include "application/InteractiveDialogModel.h"

class QLabel;
class QVBoxLayout;

namespace Mattermost {

class Backend;

class ServerDialog : public QDialog {
public:
    ServerDialog(Backend& backend,
                 const QJsonObject& dialog,
                 const QString& url,
                 const QString& channelId,
                 const QString& teamId,
                 QWidget* parent = nullptr);

    void reject() override;

private:
    using FieldBinding = std::function<QJsonValue()>;

    void addElement(const QJsonObject& element, QVBoxLayout* layout);
    void submit();
    void showValidationError(const QString& message);

    InteractiveDialogModel model_;
    QVector<FieldBinding> fields_;
    QLabel* errorLabel_ = nullptr;
    QVBoxLayout* fieldsLayout_ = nullptr;
};

} // namespace Mattermost
