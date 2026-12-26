#pragma once
// For tests only: a stand-in for the frame generators, so that one that throws, makes nothing or hangs can be tried.
#include "fg/FrameMaker.h"

#include <functional>
#include <string>

using MakerFactory = std::function<std::unique_ptr<FrameMaker>(const std::string& name, Gpu& gpu, const MakerSetup& setup)>;
// Empty: the real ones again. Not to be changed while a file plays.
void SetTestMaker(MakerFactory factory);
// A player created while one is set takes every generator for one that can run.
bool HasTestMaker();
