#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

namespace hound::ui {

struct UrlBarState {
  std::string text;
  std::size_t cursor = 0;
  bool focused = true;
};

inline UrlBarState insert_text(UrlBarState state, const std::string& input) {
  if (input.empty()) {
    return state;
  }
  state.text.insert(state.cursor, input);
  state.cursor += input.size();
  return state;
}

inline UrlBarState backspace(UrlBarState state) {
  if (state.cursor == 0 || state.text.empty()) {
    return state;
  }
  state.text.erase(state.cursor - 1, 1);
  state.cursor -= 1;
  return state;
}

inline UrlBarState delete_forward(UrlBarState state) {
  if (state.cursor >= state.text.size()) {
    return state;
  }
  state.text.erase(state.cursor, 1);
  return state;
}

inline UrlBarState move_left(UrlBarState state) {
  if (state.cursor > 0) {
    state.cursor -= 1;
  }
  return state;
}

inline UrlBarState move_right(UrlBarState state) {
  if (state.cursor < state.text.size()) {
    state.cursor += 1;
  }
  return state;
}

inline UrlBarState move_home(UrlBarState state) {
  state.cursor = 0;
  return state;
}

inline UrlBarState move_end(UrlBarState state) {
  state.cursor = state.text.size();
  return state;
}

inline UrlBarState set_text(UrlBarState state, std::string text) {
  state.text = std::move(text);
  state.cursor = state.text.size();
  return state;
}

} // namespace hound::ui
