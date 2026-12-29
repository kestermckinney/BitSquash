#pragma once

#include <QStringList>

class QWidget;

namespace bs {

void showChecksums(QWidget* parent, const QStringList& paths = {});

}
