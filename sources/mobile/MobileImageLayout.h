// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

namespace Mattermost {
class MobileImageLayout final : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
public:
    using QObject::QObject;
    Q_INVOKABLE QVariantMap calculate(const QVariantList& media, int width) const;
};
}
