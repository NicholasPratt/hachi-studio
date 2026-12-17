#pragma once
#include "../Project/Project.h"

std::unique_ptr<juce::DocumentWindow> makePedalboardWindow(AudioEngine&, Project&, int track);
