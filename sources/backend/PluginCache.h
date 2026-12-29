// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <functional>

namespace Mattermost {

// Owned by one account's sidebar cache. No callbacks into plugin modules.
class PluginCache {
public:
    QJsonObject read(const QString& id) const { return data.value(id).toObject(); }

    bool replace(const QString& id, const QJsonObject& value)
    {
        if (id.isEmpty() || id.size() > 256) return false;
        if (read(id) == value) return true;
        auto next = data;
        if (value.isEmpty()) {
            next.remove(id);
        } else {
            const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Compact);
            if (bytes.size() > PerPlugin) return false;
            // Detach strings and other storage from the unloadable module.
            const auto copy = QJsonDocument::fromJson(bytes);
            if (!copy.isObject()) return false;
            next.insert(id, copy.object());
            if (QJsonDocument(next).toJson(QJsonDocument::Compact).size() > Total) return false;
        }
        data = next;
        if (changed) changed();
        return true;
    }

    void restore(const QJsonObject& saved)
    {
        data = {};
        if (QJsonDocument(saved).toJson(QJsonDocument::Compact).size() > Total) return;
        for (auto it = saved.begin(); it != saved.end(); ++it) {
            const auto value = it.value().toObject();
            if (!it.key().isEmpty() && it.key().size() <= 256 && !value.isEmpty()
                && QJsonDocument(value).toJson(QJsonDocument::Compact).size() <= PerPlugin)
                data.insert(it.key(), value);
        }
    }

    QJsonObject snapshot() const { return data; }
    std::function<void()> changed;

private:
    static constexpr int PerPlugin = 128 * 1024;
    static constexpr int Total = 512 * 1024;
    QJsonObject data;
};
} // namespace Mattermost
