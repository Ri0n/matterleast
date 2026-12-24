// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QImage>
#include <memory>

namespace Mattermost {

class AttachmentImageDialog final : public QDialog
{
    Q_OBJECT
public:
    AttachmentImageDialog(QWidget* parent, const QString& path, const QImage& image);
    QString takeFile();

private:
    struct Output;
    std::shared_ptr<Output> output_;
};

} // namespace Mattermost
