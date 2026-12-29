#pragma once

#include <QStringList>

class QWidget;

namespace bs {
void showSlideshow(QWidget* parent, const QString& folder, const QStringList& images);
}
