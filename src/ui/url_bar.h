#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace hound::ui {

struct UrlBarState {
  std::string text;
  std::size_t cursor = 0;
  std::size_t selection_anchor = 0;
  bool focused = true;
};

inline bool has_selection(const UrlBarState& state) {
  return state.cursor != state.selection_anchor;
}

inline std::size_t selection_start(const UrlBarState& state) {
  return std::min(state.cursor, state.selection_anchor);
}

inline std::size_t selection_end(const UrlBarState& state) {
  return std::max(state.cursor, state.selection_anchor);
}

inline std::string selected_text(const UrlBarState& state) {
  if (!has_selection(state)) {
    return {};
  }
  const auto start = selection_start(state);
  const auto end = selection_end(state);
  return state.text.substr(start, end - start);
}

inline UrlBarState clear_selection(UrlBarState state) {
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState collapse_selection_left(UrlBarState state) {
  if (has_selection(state)) {
    state.cursor = selection_start(state);
    state.selection_anchor = state.cursor;
  }
  return state;
}

inline UrlBarState collapse_selection_right(UrlBarState state) {
  if (has_selection(state)) {
    state.cursor = selection_end(state);
    state.selection_anchor = state.cursor;
  }
  return state;
}

inline UrlBarState delete_selection(UrlBarState state) {
  if (!has_selection(state)) {
    return state;
  }
  const auto start = selection_start(state);
  const auto end = selection_end(state);
  state.text.erase(start, end - start);
  state.cursor = start;
  state.selection_anchor = start;
  return state;
}

inline UrlBarState select_all(UrlBarState state) {
  state.selection_anchor = 0;
  state.cursor = state.text.size();
  return state;
}

inline UrlBarState insert_text(UrlBarState state, const std::string& input) {
  if (input.empty()) {
    return state;
  }
  if (has_selection(state)) {
    state = delete_selection(std::move(state));
  }
  state.text.insert(state.cursor, input);
  state.cursor += input.size();
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState backspace(UrlBarState state) {
  if (has_selection(state)) {
    return delete_selection(std::move(state));
  }
  if (state.cursor == 0 || state.text.empty()) {
    return state;
  }
  state.text.erase(state.cursor - 1, 1);
  state.cursor -= 1;
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState delete_forward(UrlBarState state) {
  if (has_selection(state)) {
    return delete_selection(std::move(state));
  }
  if (state.cursor >= state.text.size()) {
    return state;
  }
  state.text.erase(state.cursor, 1);
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState move_left(UrlBarState state) {
  if (has_selection(state)) {
    return collapse_selection_left(std::move(state));
  }
  if (state.cursor > 0) {
    state.cursor -= 1;
  }
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState move_right(UrlBarState state) {
  if (has_selection(state)) {
    return collapse_selection_right(std::move(state));
  }
  if (state.cursor < state.text.size()) {
    state.cursor += 1;
  }
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState move_home(UrlBarState state) {
  state.cursor = 0;
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState move_end(UrlBarState state) {
  state.cursor = state.text.size();
  state.selection_anchor = state.cursor;
  return state;
}

inline UrlBarState set_text(UrlBarState state, std::string text) {
  state.text = std::move(text);
  state.cursor = state.text.size();
  state.selection_anchor = state.cursor;
  return state;
}

} // namespace hound::ui
