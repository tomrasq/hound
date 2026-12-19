#include "url/url.h"

#include <cstddef>

namespace hound::url {
namespace {

bool starts_with(std::string_view value, std::string_view prefix) {
  return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

std::string normalize_path(std::string_view path) {
  if (path.empty()) {
    return "/";
  }
  if (path.front() != '/') {
    return std::string("/") + std::string(path);
  }
  return std::string(path);
}

} // namespace

std::string Url::to_string() const {
  if (!raw.empty()) {
    return raw;
  }
  if (scheme == "file") {
    return "file://" + path;
  }
  if (scheme.empty()) {
    return path;
  }
  if (host.empty()) {
    return scheme + ":" + path;
  }
  return scheme + "://" + host + path;
}

bool Url::is_file() const { return scheme == "file"; }
bool Url::is_http() const { return scheme == "http" || scheme == "https"; }

// Upper bound on URL length so a corrupt or malicious input can't make us
// allocate gigabytes for a single URL string.
constexpr std::size_t kMaxUrlLength = 64 * 1024;

std::optional<Url> parse(std::string_view input) {
  if (input.empty() || input.size() > kMaxUrlLength) {
    return std::nullopt;
  }

  // about:blank (or about:*)
  if (starts_with(input, "about:")) {
    Url url;
    url.scheme = "about";
    url.path = std::string(input.substr(6));
    url.raw = std::string(input);
    return url;
  }

  // file://
  if (starts_with(input, "file://")) {
    Url url;
    url.scheme = "file";
    url.path = std::string(input.substr(7));
    if (url.path.empty()) {
      url.path = "/";
    }
    url.raw = url.to_string();
    return url;
  }

  // http(s)://
  const auto scheme_sep = input.find("://");
  if (scheme_sep != std::string_view::npos) {
    const auto scheme = input.substr(0, scheme_sep);
    const auto rest = input.substr(scheme_sep + 3);
    const auto slash = rest.find('/');
    Url url;
    url.scheme = std::string(scheme);
    if (slash == std::string_view::npos) {
      url.host = std::string(rest);
      url.path = "/";
    } else {
      url.host = std::string(rest.substr(0, slash));
      url.path = normalize_path(rest.substr(slash));
    }
    url.raw = url.to_string();
    return url;
  }

  // Bare absolute path -> file URL
  if (!input.empty() && input.front() == '/') {
    Url url;
    url.scheme = "file";
    url.path = std::string(input);
    url.raw = url.to_string();
    return url;
  }

  // Fallback: treat as relative path.
  Url url;
  url.path = std::string(input);
  url.raw = url.path;
  return url;
}

std::optional<Url> resolve(const Url& base, std::string_view reference) {
  if (reference.empty()) {
    return base;
  }

  // Absolute path reference (starts with '/'): keep scheme+host from base,
  // replace only the path. Must be checked before parse(), because parse()
  // would treat "/test" as a file:// URL with scheme="file".
  if (reference.front() == '/') {
    if (base.raw.size() > kMaxUrlLength) {
      return std::nullopt;
    }
    Url out = base;
    out.raw.clear();  // Clear cached raw so to_string() rebuilds from updated path
    out.path = std::string(reference);
    out.raw = out.to_string();
    return out;
  }

  auto ref = parse(reference);
  if (!ref) {
    return std::nullopt;
  }
  if (!ref->scheme.empty()) {
    return ref;
  }

  // Relative reference against base.
  if (base.raw.size() > kMaxUrlLength) {
    return std::nullopt;
  }
  Url out = base;
  out.raw.clear();  // Clear cached raw so to_string() rebuilds from updated path
  const auto slash = base.path.rfind('/');
  const std::string dir = (slash == std::string::npos) ? std::string("/") : base.path.substr(0, slash + 1);
  out.path = dir + std::string(reference);
  out.raw = out.to_string();
  return out;
}

} // namespace hound::url
