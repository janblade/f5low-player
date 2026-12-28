#pragma once
#include "Gpu.h"

#include <string>

// A small JPEG from the internet as R8G8B8A8, not larger than maxWidth x maxHeight. Empty (width 0): it is not one.
Image DecodeJpeg(const std::string& data, uint32_t maxWidth, uint32_t maxHeight);
