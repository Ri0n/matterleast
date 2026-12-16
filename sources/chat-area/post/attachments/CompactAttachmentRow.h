#pragma once

#include <QPointer>
#include <QTemporaryFile>
#include <QWidget>

class QLabel;
class QNetworkReply;
class QResizeEvent;
class QToolButton;

namespace Mattermost {

class AttachmentService;
class BackendFile;

// No previews or embedded media controls: one predictable-height file row.
class CompactAttachmentRow final : public QWidget
{
public:
    CompactAttachmentRow(AttachmentService& attachments, const BackendFile& file,
                         QWidget* parent = nullptr);
    ~CompactAttachmentRow() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void beginDownload(const QString& destination, bool openAfter);
    void refreshName();
    void openLocalFile(const QString& path);

    AttachmentService& _attachments;
    QString _fileId;
    QString _fileName;
    QString _mimeType;
    qint64 _fileSize = 0;
    QTemporaryFile _temporaryFile;
    QPointer<QNetworkReply> _downloadReply;
    QLabel* _nameLabel = nullptr;
    QToolButton* _saveButton = nullptr;
    QToolButton* _openButton = nullptr;
    QToolButton* _cancelButton = nullptr;
};

} // namespace Mattermost
