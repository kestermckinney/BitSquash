#include "Slideshow.h"

#include <QDialog>
#include <QDir>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QVBoxLayout>
#include <algorithm>

namespace bs {
namespace {

class PanArea final : public QScrollArea {
public:
    using QScrollArea::QScrollArea;

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return QScrollArea::mousePressEvent(event);
        previous_ = event->position();
        viewport()->setCursor(Qt::ClosedHandCursor);
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!event->buttons().testFlag(Qt::LeftButton)) return QScrollArea::mouseMoveEvent(event);
        const auto delta = (event->position() - previous_).toPoint();
        previous_ = event->position();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        viewport()->setCursor(Qt::OpenHandCursor);
        QScrollArea::mouseReleaseEvent(event);
    }

private:
    QPointF previous_;
};

class Slideshow final : public QDialog {
public:
    Slideshow(QWidget* parent, QString folder, QStringList images)
        : QDialog(parent), folder_(std::move(folder)), images_(std::move(images)) {
        setAttribute(Qt::WA_DeleteOnClose);
        auto* layout = new QVBoxLayout(this);
        auto* controls = new QHBoxLayout;
        layout->addLayout(controls);
        auto button = [this, controls](const QString& title, const QKeySequence& shortcut, auto action) {
            auto* control = new QPushButton(title, this);
            controls->addWidget(control);
            connect(control, &QPushButton::clicked, this, action);
            if (!shortcut.isEmpty()) {
                auto* key = new QShortcut(shortcut, this);
                connect(key, &QShortcut::activated, this, action);
            }
        };
        button(tr("Previous"), QKeySequence(Qt::Key_Left), [this] { advance(-1); });
        button(tr("Next"), QKeySequence(Qt::Key_Right), [this] { advance(1); });
        controls->addStretch();
        button(tr("Zoom Out"), QKeySequence::ZoomOut, [this] { changeZoom(0.8); });
        button(tr("Zoom In"), QKeySequence::ZoomIn, [this] { changeZoom(1.25); });
        button(tr("Actual Size"), QKeySequence(Qt::Key_1), [this] { scale_ = 1.0; render(); });
        button(tr("Fit"), QKeySequence(Qt::Key_0), [this] { scale_ = 0.0; render(); });
        button(tr("Close"), {}, [this] { close(); });
        scroll_ = new PanArea(this);
        scroll_->setAlignment(Qt::AlignCenter);
        scroll_->viewport()->setCursor(Qt::OpenHandCursor);
        frame_ = new QLabel(scroll_);
        frame_->setAttribute(Qt::WA_TransparentForMouseEvents);
        frame_->setAlignment(Qt::AlignCenter);
        scroll_->setWidget(frame_);
        layout->addWidget(scroll_, 1);
        readFrame();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QDialog::resizeEvent(event);
        if (scroll_ && scale_ == 0.0) render();
    }

private:
    void advance(int offset) {
        position_ = (position_ + offset + images_.size()) % images_.size();
        readFrame();
    }

    void readFrame() {
        const auto& name = images_.at(position_);
        setWindowTitle(name);
        QImageReader reader(QDir(folder_).filePath(name));
        reader.setAutoTransform(true);
        image_ = reader.read();
        render();
    }

    QSize fitSize() const {
        return image_.size().scaled(scroll_->viewport()->size() - QSize(2, 2), Qt::KeepAspectRatio);
    }

    void changeZoom(double multiplier) {
        if (!image_.isNull() && scale_ == 0.0) scale_ = static_cast<double>(fitSize().width()) / image_.width();
        scale_ = std::clamp(scale_ * multiplier, 0.05, 8.0);
        render();
    }

    void render() {
        if (image_.isNull()) {
            frame_->setText(tr("Cannot show this image"));
            frame_->resize(frame_->sizeHint());
            return;
        }
        const auto dimensions = scale_ == 0.0 ? fitSize() : image_.size() * scale_;
        if (dimensions.isEmpty()) return;
        auto* viewport = scroll_->viewport();
        auto* horizontal = scroll_->horizontalScrollBar();
        auto* vertical = scroll_->verticalScrollBar();
        const double x = (horizontal->value() + viewport->width() / 2.0) / std::max(1, frame_->width());
        const double y = (vertical->value() + viewport->height() / 2.0) / std::max(1, frame_->height());
        frame_->setPixmap(QPixmap::fromImage(image_).scaled(dimensions.boundedTo(QSize(8192, 8192)),
                                                          Qt::KeepAspectRatio, Qt::SmoothTransformation));
        frame_->resize(frame_->pixmap().size());
        horizontal->setValue(qRound(x * frame_->width() - viewport->width() / 2.0));
        vertical->setValue(qRound(y * frame_->height() - viewport->height() / 2.0));
    }

    QString folder_;
    QStringList images_;
    qsizetype position_ = 0;
    double scale_ = 0.0;
    QImage image_;
    PanArea* scroll_ = nullptr;
    QLabel* frame_ = nullptr;
};

} // namespace

void showSlideshow(QWidget* parent, const QString& folder, const QStringList& images) {
    if (images.isEmpty()) return;
    auto* slideshow = new Slideshow(parent, folder, images);
    slideshow->showFullScreen();
}

} // namespace bs
