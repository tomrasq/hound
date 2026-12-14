#pragma once

#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace hound::util {

template <typename T>
struct Ok {
  T value;
};

struct Err {
  std::string message;
};

template <typename T>
class Result {
public:
  Result(Ok<T> ok) : data_(std::move(ok.value)) {}
  Result(Err err) : data_(std::move(err)) {}

  bool ok() const { return std::holds_alternative<T>(data_); }
  bool error() const { return std::holds_alternative<Err>(data_); }

  const T& value() const { return std::get<T>(data_); }
  T& value() { return std::get<T>(data_); }

  const std::string& message() const { return std::get<Err>(data_).message; }

private:
  std::variant<T, Err> data_;
};

} // namespace hound::util
