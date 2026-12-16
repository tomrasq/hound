#pragma once

#include <string>

#include "url/url.h"

namespace hound::net {

struct FetchResponse {
  bool ok = false;
  int status = 0;
  std::string body;
  std::string content_type;
  std::string effective_url;
  std::string error;
};

FetchResponse fetch(const url::Url& url, int timeout_ms = 20000);

} // namespace hound::net
