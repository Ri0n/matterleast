// SPDX-License-Identifier: MIT
#pragma once
#include <QVariantMap>
#include <atomic>

// One implementation per module. Both functions run on the plugin worker.
namespace DirectoryClient {
QVariantMap localIdentity();
QVariantMap lookup(const QVariantMap& args, const std::atomic_bool& canceled);
}
