#pragma once
// The mockup's shapes, which RmlUi cannot draw by itself: its icons, and boxes with cut corners.
#include "media/Gpu.h"

#include <RmlUi/Core/Decorator.h>

#include <memory>

// White on transparent (premultiplied), its size in dp times scale; colour it with image-color. Empty name: 1x1 clear.
Image DrawIcon(const std::string& name, float scale);

// "decorator: cut(top-left top-right bottom-right bottom-left slant colour)": the sizes of the cut corners; slant cuts
// the whole right end from its bottom. Call after Rml::Initialise, keep until after Rml::Shutdown.
std::unique_ptr<Rml::DecoratorInstancer> RegisterCutDecorator();
