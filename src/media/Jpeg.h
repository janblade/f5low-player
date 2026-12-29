#pragma once
#include "Gpu.h"

#include <string>

// A small JPEG from the internet as R8G8B8A8; larger than maxWidth x maxHeight it is refused. It is made smaller, in its own
// shape, until it fits fitWidth x fitHeight (0: as it is). Empty (width 0): it is not one.
Image DecodeJpeg(const std::string& data, uint32_t maxWidth, uint32_t maxHeight, uint32_t fitWidth = 0, uint32_t fitHeight = 0);
