// SPDX-License-Identifier: LGPL-3.0-or-later
#include "AttachmentImageDialog.h"

#include "backend/AttachmentUploadService.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"

#include <QDialogButtonBox>
#include <QEvent>
#include <QIcon>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSaveFile>
#include <QStyle>
#include <QThread>
#include <QVBoxLayout>
#include <functional>
#include <utility>

namespace Mattermost {
namespace {

class ImageActionButton final : public QPushButton
{
public:
    ImageActionButton(const QString& text, const QString& resource, QWidget* parent)
        : QPushButton(text, parent), resource_(resource)
    {
        sizeInterfaceAction(this, 16);
        refreshIcon();
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
            refreshIcon();
    }

private:
    void refreshIcon()
    {
        const auto color = palette().color(QPalette::Active, QPalette::ButtonText);
        setIcon(IconUtils::tintedSymbolicIcon(resource_, color));
    }

    const QString resource_;
};

// Crop coordinates are pixel boundaries in the rotated image, never preview pixels.
class CropCanvas final : public QWidget
{
public:
    explicit CropCanvas(QWidget* parent) : QWidget(parent)
    {
        setObjectName(QStringLiteral("attachmentCropCanvas"));
        setMinimumSize(160, 120);
        setMouseTracking(true);
    }

    void setImage(const QImage& image)
    {
        original_ = image.size();
        preview_ = image.width() > 1600 || image.height() > 1600
            ? image.scaled(1600, 1600, Qt::KeepAspectRatio, Qt::SmoothTransformation)
            : image;
        preview_.setDevicePixelRatio(1);
        reset();
    }

    void reset()
    {
        turns_ = 0;
        crop_ = QRect(QPoint(), original_);
        refresh();
    }

    void rotate(int direction)
    {
        const auto size = imageSize();
        const int x = direction > 0 ? size.height() - crop_.y() - crop_.height() : crop_.y();
        const int y = direction > 0 ? crop_.x() : size.width() - crop_.x() - crop_.width();
        crop_ = QRect(x, y, crop_.height(), crop_.width());
        turns_ = (turns_ + direction + 4) % 4;
        refresh();
    }

    int turns() const { return turns_; }
    QRect crop() const { return crop_; }
    std::function<void()> changed;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), palette().brush(QPalette::Dark));
        if (preview_.isNull()) return;

        const QRectF target = imageRect();
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.translate(target.center());
        p.rotate(turns_ * 90);
        QSizeF size = target.size();
        if (turns_ % 2) size.transpose();
        p.drawImage(QRectF(-size.width()/2, -size.height()/2, size.width(), size.height()), preview_);
        p.restore();

        const QRectF box = selection();
        QPainterPath shade;
        shade.addRect(target);
        shade.addRect(box);
        p.fillPath(shade, QColor(0, 0, 0, 135));
        p.setPen(QPen(QColor(255, 255, 255, 120), 1));
        if (drag_ && box.width() > 36 && box.height() > 36) {
            for (int i : {1, 2}) {
                const auto x = box.left() + i * box.width() / 3;
                const auto y = box.top() + i * box.height() / 3;
                p.drawLine(QLineF(x, box.top(), x, box.bottom()));
                p.drawLine(QLineF(box.left(), y, box.right(), y));
            }
        }
        p.setPen(QPen(Qt::white, 2));
        p.drawRect(box);
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        for (auto x : {box.left(), box.right()})
            for (auto y : {box.top(), box.bottom()})
                p.drawRect(QRectF(x - 4, y - 4, 8, 8));
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || preview_.isNull()) return;
        const auto pos = position(event);
        if (!imageRect().adjusted(-7, -7, 7, 7).contains(pos)) return;
        drag_ = hit(pos);
        start_ = pixel(pos);
        before_ = crop_;
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (preview_.isNull()) return;
        const auto pos = position(event);
        if (drag_) {
            adjust(pixel(pos));
            return;
        }
        const int mode = hit(pos);
        if (mode == Move) setCursor(Qt::SizeAllCursor);
        else if (mode == Draw) setCursor(Qt::CrossCursor);
        else if (mode == Left || mode == Right) setCursor(Qt::SizeHorCursor);
        else if (mode == Top || mode == Bottom) setCursor(Qt::SizeVerCursor);
        else setCursor(mode == (Left | Top) || mode == (Right | Bottom)
                       ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (!drag_ || event->button() != Qt::LeftButton) return;
        adjust(pixel(position(event)));
        drag_ = 0;
        update();
    }

private:
    enum { Left = 1, Right = 2, Top = 4, Bottom = 8, Move = 16, Draw = 32 };

    static QPointF position(QMouseEvent* event)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        return event->position();
#else
        return event->localPos();
#endif
    }

    QSize imageSize() const { return turns_ % 2 ? original_.transposed() : original_; }

    QRectF imageRect() const
    {
        QRectF target(QPointF(), QSizeF(imageSize()).scaled(
            QSizeF(width() - 20, height() - 20), Qt::KeepAspectRatio));
        target.moveCenter(QRectF(rect()).center());
        return target;
    }

    QRectF selection() const
    {
        const auto target = imageRect();
        const auto scale = target.width() / imageSize().width();
        return QRectF(target.topLeft() + QPointF(crop_.topLeft()) * scale,
                      QSizeF(crop_.size()) * scale);
    }

    QPoint pixel(QPointF pos) const
    {
        const auto target = imageRect();
        const auto size = imageSize();
        return QPoint(qBound(0, qRound((pos.x() - target.x()) * size.width() / target.width()), size.width()),
                      qBound(0, qRound((pos.y() - target.y()) * size.height() / target.height()), size.height()));
    }

    int hit(QPointF pos) const
    {
        const auto box = selection();
        if (!box.adjusted(-7, -7, 7, 7).contains(pos)) return Draw;
        int edges = 0;
        if (qAbs(pos.x() - box.left()) <= 7) edges |= Left;
        else if (qAbs(pos.x() - box.right()) <= 7) edges |= Right;
        if (qAbs(pos.y() - box.top()) <= 7) edges |= Top;
        else if (qAbs(pos.y() - box.bottom()) <= 7) edges |= Bottom;
        if (edges) return edges;
        return crop_.size() == imageSize() ? Draw : Move;
    }

    void adjust(QPoint pos)
    {
        const auto size = imageSize();
        if (drag_ == Move) {
            const QPoint origin = before_.topLeft() + pos - start_;
            crop_.moveTo(qBound(0, origin.x(), size.width() - before_.width()),
                         qBound(0, origin.y(), size.height() - before_.height()));
        } else if (drag_ == Draw) {
            const int w = qAbs(pos.x() - start_.x());
            const int h = qAbs(pos.y() - start_.y());
            crop_ = w && h ? QRect(qMin(start_.x(), pos.x()), qMin(start_.y(), pos.y()), w, h) : before_;
        } else {
            crop_ = before_;
            if (drag_ & Left) crop_.setLeft(qMin(pos.x(), before_.right()));
            if (drag_ & Right) crop_.setRight(qMax(pos.x() - 1, before_.left()));
            if (drag_ & Top) crop_.setTop(qMin(pos.y(), before_.bottom()));
            if (drag_ & Bottom) crop_.setBottom(qMax(pos.y() - 1, before_.top()));
        }
        refresh();
    }

    void refresh()
    {
        update();
        if (changed) changed();
    }

    QImage preview_;
    QSize original_;
    QRect crop_, before_;
    QPoint start_;
    int turns_ = 0;
    int drag_ = 0;
};

} // namespace

// An abandoned encode (Cancel or destruction of the composer) owns its file
// until the worker finishes. Only takeFile transfers ownership to the draft.
struct AttachmentImageDialog::Output {
    QString path;
    bool generated = false;
    ~Output()
    {
        if (generated && !path.isEmpty())
            AttachmentUploadService::removeManagedLocalFile(path);
    }
};

QString AttachmentImageDialog::takeFile()
{
    return std::exchange(output_->path, QString());
}

AttachmentImageDialog::AttachmentImageDialog(QWidget* parent, const QString& path, const QImage& image)
    : QDialog(parent), output_(std::make_shared<Output>())
{
    setObjectName(QStringLiteral("attachmentImageDialog"));
    setWindowTitle(tr("Edit image"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(600, 460);

    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(tr("Loading image…"), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* canvas = new CropCanvas(this);
    layout->addWidget(canvas, 1);
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    auto* left = new ImageActionButton(tr("Rotate left"), QStringLiteral(":/icons/rotate-left"), this);
    auto* right = new ImageActionButton(tr("Rotate right"), QStringLiteral(":/icons/rotate-right"), this);
    auto* reset = new ImageActionButton(tr("Reset"), QStringLiteral(":/icons/refresh"), this);
    reset->setObjectName(QStringLiteral("resetImage"));
    right->setObjectName(QStringLiteral("rotateRight"));
    left->setObjectName(QStringLiteral("rotateLeft"));
    for (auto* button : {left, right, reset}) {
        button->setAutoDefault(false);
        button->setEnabled(false);
        actions->addWidget(button);
    }
    actions->addStretch();
    auto* dimensions = new QLabel(this);
    actions->addWidget(dimensions);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto* attach = new ImageActionButton(tr("Attach"), QStringLiteral(":/icons/paperclip"), buttons);
    buttons->addButton(attach, QDialogButtonBox::AcceptRole);
    auto* cancel = buttons->button(QDialogButtonBox::Cancel);
    if (cancel->icon().isNull())
        cancel->setIcon(cancel->style()->standardIcon(QStyle::SP_DialogCancelButton));
    sizeInterfaceAction(cancel, 16);
    attach->setObjectName(QStringLiteral("attachImage"));
    attach->setDefault(true);
    attach->setEnabled(false);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(left, &QPushButton::clicked, canvas, [canvas] { canvas->rotate(-1); });
    connect(right, &QPushButton::clicked, canvas, [canvas] { canvas->rotate(1); });
    connect(reset, &QPushButton::clicked, canvas, &CropCanvas::reset);

    const auto ready = [=](const QImage& source, bool animated) {
        if (source.isNull()) {
            hint->setText(tr("Preview unavailable. You can attach the original file."));
            canvas->hide();
            attach->setEnabled(true);
            connect(attach, &QPushButton::clicked, this, [this, path] {
                output_->path = path;
                accept();
            });
            return;
        }
        const auto modified = [canvas, size = source.size()] {
            return canvas->turns() != 0 || canvas->crop().size() != size;
        };
        canvas->changed = [=] {
            const auto size = canvas->crop().size();
            dimensions->setText(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
            reset->setEnabled(modified());
            hint->setText(animated && modified()
                ? tr("Edits will attach the first frame as a still PNG.")
                : tr("Drag to crop. Move the selection or drag its edges to resize."));
        };
        canvas->setImage(source);
        left->setEnabled(true);
        right->setEnabled(true);
        attach->setEnabled(true);
        connect(attach, &QPushButton::clicked, this, [=] {
            if (!path.isEmpty() && !modified()) {
                output_->path = path;
                accept();
                return;
            }
            const auto crop = canvas->crop();
            const int turns = canvas->turns();
            for (auto* button : {left, right, reset, attach}) button->setEnabled(false);
            canvas->setEnabled(false);
            hint->setText(tr("Preparing image…"));
            const auto output = output_;
            auto* worker = QThread::create([source, turns, crop, output] {
                // Crop first to avoid allocating an extra full-resolution rotated image.
                const QTransform rotation = QTransform().rotate(90 * turns);
                const auto inverse = QImage::trueMatrix(rotation, source.width(), source.height()).inverted();
                const QRect region = inverse.mapRect(crop);
                if (!source.rect().contains(region)) return;
                const auto part = region == source.rect() ? source : source.copy(region);
                const auto result = turns ? part.transformed(rotation) : part;
                if (result.isNull() || result.size() != crop.size()) return;
                const QString target = AttachmentUploadService::newClipboardFilePath();
                if (target.isEmpty()) return;
                QSaveFile file(target);
                if (file.open(QIODevice::WriteOnly) && result.save(&file, "PNG") && file.commit()) {
                    output->generated = true;
                    output->path = target;
                }
            });
            connect(worker, &QThread::finished, worker, &QObject::deleteLater);
            connect(worker, &QThread::finished, this, [=] {
                if (!isVisible()) return;
                if (!output->path.isEmpty()) {
                    accept();
                    return;
                }
                canvas->setEnabled(true);
                for (auto* button : {left, right, attach}) button->setEnabled(true);
                reset->setEnabled(modified());
                hint->setText(tr("Could not save the image. Check free space and try again."));
            });
            worker->start();
        });
    };
    if (!image.isNull()) {
        ready(image, false);
        return;
    }
    struct Decoded { QImage image; bool animated = false; };
    auto decoded = std::make_shared<Decoded>();
    auto* worker = QThread::create([path, decoded] {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const auto size = reader.size();
        if (!size.isValid() || qint64(size.width()) * size.height() > 50000000) return;
        decoded->animated = reader.supportsAnimation() && reader.imageCount() != 1;
        decoded->image = reader.read();
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [ready, decoded] {
        ready(decoded->image, decoded->animated);
    });
    worker->start();
}

} // namespace Mattermost
