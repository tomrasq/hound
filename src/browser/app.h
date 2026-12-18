#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "layout/document_layout.h"
#include "ui/url_bar.h"

namespace hound::browser {

struct AppState {
  int window_width = 1280;
  int window_height = 800;
  bool running = true;
  ui::UrlBarState url_bar{{"about:welcome"}, 13, 13, true};
  std::size_t url_scroll = 0;
  std::string current_url = "about:welcome";
  std::string status = "Ready. Type a file:// URL or local path and press Enter.";
  layout::DocumentLayout document;
  bool has_document = false;
  float scroll_y = 0.0f;  // rendered scroll position (pixels)
  float scroll_x = 0.0f;  // rendered horizontal scroll position (pixels)
  std::vector<std::string> history_back;
  std::vector<std::string> history_forward;
  bool url_dragging = false;
};

int run();

} // namespace hound::browser
