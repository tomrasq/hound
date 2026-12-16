#include "net/fetch.h"

#include <curl/curl.h>

#include <algorithm>
#include <cstddef>
#include <string>

namespace hound::net {
namespace {

// Upper bound on a single fetched body so a runaway response can't exhaust
// memory (~10MB, enough for HTML/CSS/small resources).
constexpr std::size_t kMaxFetchBytes = 10 * 1024 * 1024;

size_t write_body(char* ptr, size_t size, size_t nmemb, void* userdata) {
  const size_t total = size * nmemb;
  auto* out = static_cast<std::string*>(userdata);
  if (out->size() + total > kMaxFetchBytes) return 0; // abort: too large
  out->append(ptr, total);
  return total;
}

size_t write_header(char* ptr, size_t size, size_t nmemb, void* userdata) {
  const size_t total = size * nmemb;
  auto* content_type = static_cast<std::string*>(userdata);
  const std::string line(ptr, total);
  const std::string prefix = "content-type:";
  if (line.size() >= prefix.size()) {
    bool match = true;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
      const char a = line[i];
      const char b = prefix[i];
      const char la = (a >= 'A' && a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a;
      if (la != b) {
        match = false;
        break;
      }
    }
    if (match) {
      std::size_t start = prefix.size();
      while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) {
        ++start;
      }
      std::size_t end = line.size();
      while (end > start && (line[end - 1] == '\r' || line[end - 1] == '\n' || line[end - 1] == ' ')) {
        --end;
      }
      *content_type = line.substr(start, end - start);
    }
  }
  return total;
}

} // namespace

FetchResponse fetch(const url::Url& url, int timeout_ms) {
  FetchResponse response;

  CURL* curl = curl_easy_init();
  if (!curl) {
    response.error = "failed to initialize curl";
    return response;
  }

  const std::string url_str = url.to_string();
  std::string body;
  std::string content_type;

  curl_easy_setopt(curl, CURLOPT_URL, url_str.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_body);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, write_header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &content_type);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "hound/0.1");
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, ""); // enable curl's default decompression
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, std::min(10000, timeout_ms));
  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

  const CURLcode code = curl_easy_perform(curl);
  if (code != CURLE_OK) {
    response.error = curl_easy_strerror(code);
    curl_easy_cleanup(curl);
    return response;
  }

  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  char* effective = nullptr;
  curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective);

  response.ok = true;
  response.status = static_cast<int>(status);
  response.body = std::move(body);
  response.content_type = std::move(content_type);
  response.effective_url = effective ? effective : url_str;
  curl_easy_cleanup(curl);
  return response;
}

} // namespace hound::net
