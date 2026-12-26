#pragma once
// Home's drawing: a cheetah that runs, takes off as a hawk, lands and walks as a man, and runs again. The three are one
// skeleton: forelegs, wings and arms are the same limbs, so a change moves limb by limb.
#include <RmlUi/Core/ElementInstancer.h>

#include <memory>

// The element <figure/>, 280 x 150 dp: the figure now, with the pictures between in cyan behind it.
// Call after Rml::Initialise, keep until after Rml::Shutdown.
std::unique_ptr<Rml::ElementInstancer> RegisterFigure();
// Where in its loop the figure is (seconds); for the next Render
void SetFigureTime(double seconds);
