#pragma once

#include <string>
#include <string_view>

namespace bfbc2::standard {

// The program's own settings as they come: Kristian's of 22 December 2026, without the controls. The settings file, the
// command line and the options go over them. recomplauncher.json ("new") has the same for the launcher.
void Apply();

// What "reset" in the options gives a setting back: ours, else the one that it is defined with.
std::string TextOf(std::string_view name);

}  // namespace bfbc2::standard
