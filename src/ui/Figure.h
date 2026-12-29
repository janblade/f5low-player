#pragma once
// The cheetah on Home's title bar: it runs from left to right with bursts and a sonic boom, again and again.
#include <RmlUi/Core/ElementInstancer.h>

#include <memory>

// The element <figure/>, 48 dp high and any width; its parent must clip it, as the cheetah comes from outside and leaves.
// Call after Rml::Initialise, keep until after Rml::Shutdown.
std::unique_ptr<Rml::ElementInstancer> RegisterFigure();
// Where in its run the cheetah is (seconds from 0); for the next Render. still: one picture, at rest in the same place
void SetFigureTime(double seconds, bool still = false);
