#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace hound::url {

struct Url {
  std::string scheme;
  std::string host;
  std::string path;
  std::string raw;

  std::string to_string() const;
  bool is_file() const;
  bool is_http() const;
};

std::optional<Url> parse(std::string_view input);
std::optional<Url> resolve(const Url& base, std::string_view reference);

} // namespace hound::url
