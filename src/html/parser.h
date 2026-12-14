#pragma once

#include <string_view>

#include "dom/node.h"

namespace hound::html {

dom::Node parse(std::string_view input);

} // namespace hound::html
