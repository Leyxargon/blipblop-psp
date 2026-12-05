#pragma once

#include <string>

#include "core/task.h"

Task<> readHighScoreName(std::string& name, bool& handled, bool& accepted);
