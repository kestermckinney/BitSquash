#pragma once

#include "engine/ArchiveEntry.h"

#include <string>
#include <vector>

class QImage;

// Draws the real Quick Look extension view. It is empty outside the area that the view paints.
QImage quickLookPicture(const std::string& archive, const std::vector<bs::ArchiveEntry>& entries);
