// SPDX-License-Identifier: MIT
#include "InteractiveDialogModel.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include "backend/Backend.h"
#include "backend/ServerDialogSubmission.h"

namespace Mattermost {
bool InteractiveDialogModel::fieldSupported(const QJsonObject& field)
{
    const auto type = field.value("type").toString();
    return type == QLatin1String("text") || type == QLatin1String("textarea")
        || type == QLatin1String("bool") || type == QLatin1String("radio")
        || type == QLatin1String("date") || type == QLatin1String("datetime")
        || (type == QLatin1String("select") && field.value("data_source").toString().isEmpty());
}

bool InteractiveDialogModel::supported() const
{
    QSet<QString> names;
    for (const auto& element : _definition.value("elements").toArray()) {
        const auto field = element.toObject();
        const auto name = field.value("name").toString();
        if (!element.isObject() || !fieldSupported(field) || name.isEmpty() || names.contains(name))
            return false;
        names.insert(name);
    }
    return true;
}

QVariantMap InteractiveDialogModel::presentation() const
{
    QVariantList fields;
    for (const auto& element : _definition.value("elements").toArray()) {
        const auto field = element.toObject();
        auto row = field.toVariantMap();
        row.insert("supported", element.isObject() && fieldSupported(field));
        row.insert("initialText", serverDialogDefaultText(field.value("default")));
        row.insert("initialBool", serverDialogDefaultBool(field.value("default")));
        row.insert("initialChoice", serverDialogInitialChoice(field));
        row.insert("initialMultiple", serverDialogMultiDefaults(field));
        const auto type = field.value("type").toString();
        if (type == QLatin1String("datetime")) {
            const auto date = QDateTime::fromString(serverDialogDefaultText(field.value("default")), Qt::ISODate);
            row.insert("initialText", date.isValid() ? date.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString());
        }
        fields.append(row);
    }
    QVariantMap presentation{{"title", _definition.value("title").toString()},
        {"introduction", _definition.value("introduction_text").toString()},
        {"submit", _definition.value("submit_label").toString()},
        {"elements", fields}};
    return presentation;
}

bool InteractiveDialogModel::open(Backend& session, const QJsonObject& definition,
    const QString& url, const QString& channel, const QString& team)
{
    if (active() || session.networkSession().retired())
        return false;
    _session = &session;
    _definition = definition;
    _url = url;
    _channel = channel;
    _team = team;
    _token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    connect(&session, &Backend::sessionEnding, this, &InteractiveDialogModel::clear);
    connect(&session, &QObject::destroyed, this, &InteractiveDialogModel::clear);
    const auto id = _token;
    const QPointer<InteractiveDialogModel> guard(this);
    emit changed();
    if (guard && guard->_token == id)
        emit opened(id, presentation());
    return true;
}

void InteractiveDialogModel::finish(bool accepted)
{
    const auto id = _token;
    if (_session)
        disconnect(_session.data(), nullptr, this, nullptr);
    _session.clear();
    _token.clear();
    _url.clear();
    _channel.clear();
    _team.clear();
    _definition = {};
    _busy = false;
    const QPointer<InteractiveDialogModel> guard(this);
    emit changed();
    if (guard && !id.isEmpty())
        emit closed(id, accepted);
}

void InteractiveDialogModel::clear() { finish(false); }

void InteractiveDialogModel::cancel(const QString& token)
{
    if (token.isEmpty() || token != _token || _busy)
        return;
    if (_session && !_session->networkSession().retired() && _definition.value("notify_on_cancel").toBool())
        _session->sendSubmitDialog(QJsonDocument(serverDialogRequest(
            _definition, _url, _channel, _team, {}, true)));
    finish(false);
}

QString InteractiveDialogModel::collectSubmission(const QJsonObject& definition, const QVariantList& values,
    QJsonObject& submission)
{
    const auto elements = definition.value("elements").toArray();
    if (values.size() != elements.size()) {
        return tr("Invalid dialog fields.");
    }
    QJsonObject result;
    QSet<QString> names;
    for (int index = 0; index < elements.size(); ++index) {
        const auto field = elements.at(index).toObject();
        const auto name = field.value("name").toString();
        const auto label = field.value("display_name").toString(name);
        const auto type = field.value("type").toString();
        const auto optional = field.value("optional").toBool();
        auto value = QJsonValue::fromVariant(values.at(index));
        if (name.isEmpty() || names.contains(name)) {
            return tr("Invalid dialog field name.");
        }
        names.insert(name);
        if (type == QLatin1String("text") || type == QLatin1String("textarea")) {
            value = serverDialogTextValue(values.at(index).toString(),
                type == QLatin1String("text") ? field.value("subtype").toString() : QString());
        } else if (type == QLatin1String("bool")) {
            value = values.at(index).toBool();
        } else if (type == QLatin1String("radio") || (type == QLatin1String("select")
                    && field.value("data_source").toString().isEmpty())) {
            QSet<QString> options;
            for (const auto& option : field.value("options").toArray())
                options.insert(option.toObject().value("value").toVariant().toString());
            const bool multi = type == QLatin1String("select") && field.value("multiselect").toBool();
            bool valid = true;
            if (multi) {
                valid = value.isArray();
                for (const auto& item : value.toArray())
                    valid = valid && item.isString() && options.contains(item.toString());
            } else if (!serverDialogValueMissing(value)) {
                valid = value.isString() && options.contains(value.toString());
            }
            if (!valid) {
                return tr("Invalid selection for %1.").arg(label);
            }
        } else if (type == QLatin1String("date") || type == QLatin1String("datetime")) {
            const auto text = values.at(index).toString().trimmed();
            if (text.isEmpty()) {
                value = QJsonValue();
            } else if (type == QLatin1String("date")) {
                const auto date = QDate::fromString(text, Qt::ISODate);
                if (!date.isValid()) {
                    return tr("Invalid date for %1.").arg(label);
                }
                value = date.toString(Qt::ISODate);
            } else {
                auto date = QDateTime::fromString(text, Qt::ISODate);
                if (!date.isValid())
                    date = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
                if (!date.isValid())
                    date = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm"));
                if (!date.isValid()) {
                    return tr("Invalid date/time for %1.").arg(label);
                }
                value = date.toString(Qt::ISODate);
            }
        } else {
            return tr("Unsupported interactive dialog field type: %1").arg(type);
        }
        const auto error = serverDialogFieldError(value, label, optional,
            field.value("min_length").toInt(), field.value("max_length").toInt());
        if (!error.isEmpty()) {
            return error;
        }
        if (!serverDialogValueMissing(value) || !optional)
            result.insert(name, value);
    }
    submission = std::move(result);
    return {};
}

void InteractiveDialogModel::submit(const QString& token, const QVariantList& values)
{
    if (token.isEmpty() || token != _token || _busy || !_session || _session->networkSession().retired())
        return;
    if (!supported()) {
        emit failed(token, tr("Unsupported or malformed interactive dialog."));
        return;
    }
    QJsonObject submission;
    const auto error = collectSubmission(_definition, values, submission);
    if (!error.isEmpty()) {
        emit failed(token, error);
        return;
    }
    const auto id = _token;
    const QPointer<InteractiveDialogModel> guard(this);
    const QPointer<Backend> session(_session);
    const auto request = serverDialogRequest(_definition, _url, _channel, _team, submission, false);
    _busy = true;
    emit changed();
    if (!guard || !session || guard->_token != id || guard->_session != session)
        return;
    session->sendSubmitDialog(QJsonDocument(request), [guard, session, id](bool success, const QString& error) {
        if (!guard || !session || guard->_session != session || guard->_token != id)
            return;
        if (success) {
            guard->finish(true);
        } else {
            guard->_busy = false;
            emit guard->changed();
            if (guard && guard->_token == id)
                emit guard->failed(id, error.isEmpty() ? guard->tr("Dialog submission failed.") : error);
        }
    });
}
}
