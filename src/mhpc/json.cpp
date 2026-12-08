#include <mhpc/json.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <fmt/format.h>
#include <simdjson.h>

#include "mhpc/json_util.hpp"

namespace mhpc {

Json Json::null() {
  Json value{};
  value.type_ = Type::Null;
  return value;
}

Json Json::boolean(bool input) {
  Json value{};
  value.type_ = Type::Bool;
  value.bool_ = input;
  return value;
}

Json Json::integer(std::int64_t input) {
  Json value{};
  value.type_ = Type::Int;
  value.int_ = input;
  return value;
}

Json Json::real(double input) {
  Json value{};
  value.type_ = Type::Double;
  value.double_ = input;
  return value;
}

Json Json::string(std::string input) {
  Json value{};
  value.type_ = Type::String;
  value.string_ = std::move(input);
  return value;
}

Json Json::array() {
  Json value{};
  value.type_ = Type::Array;
  return value;
}

Json Json::object() {
  Json value{};
  value.type_ = Type::Object;
  return value;
}

Json::Type Json::type() const noexcept { return type_; }
bool Json::is_null() const noexcept { return type_ == Type::Null; }
bool Json::is_object() const noexcept { return type_ == Type::Object; }
bool Json::is_array() const noexcept { return type_ == Type::Array; }
bool Json::is_string() const noexcept { return type_ == Type::String; }
bool Json::is_bool() const noexcept { return type_ == Type::Bool; }
bool Json::is_number() const noexcept { return type_ == Type::Int || type_ == Type::Double; }

std::optional<std::string_view> Json::as_string() const noexcept {
  if (type_ != Type::String) {
    return std::nullopt;
  }
  return std::string_view{string_};
}

std::optional<bool> Json::as_bool() const noexcept {
  if (type_ != Type::Bool) {
    return std::nullopt;
  }
  return bool_;
}

std::optional<std::int64_t> Json::as_int() const noexcept {
  if (type_ == Type::Int) {
    return int_;
  }
  if (type_ == Type::Double) {
    return static_cast<std::int64_t>(double_);
  }
  return std::nullopt;
}

std::optional<double> Json::as_double() const noexcept {
  if (type_ == Type::Double) {
    return double_;
  }
  if (type_ == Type::Int) {
    return static_cast<double>(int_);
  }
  return std::nullopt;
}

const Json* Json::find(std::string_view key) const noexcept {
  if (type_ != Type::Object) {
    return nullptr;
  }
  for (std::size_t index = 0; index < object_keys_.size(); index += 1) {
    if (object_keys_[index] == key) {
      return &object_values_[index];
    }
  }
  return nullptr;
}

std::optional<std::string_view> Json::string_at(std::string_view key) const noexcept {
  const Json* value = find(key);
  if (value == nullptr) {
    return std::nullopt;
  }
  return value->as_string();
}

std::optional<std::int64_t> Json::int_at(std::string_view key) const noexcept {
  const Json* value = find(key);
  if (value == nullptr) {
    return std::nullopt;
  }
  return value->as_int();
}

std::optional<bool> Json::bool_at(std::string_view key) const noexcept {
  const Json* value = find(key);
  if (value == nullptr) {
    return std::nullopt;
  }
  return value->as_bool();
}

const std::vector<Json>& Json::array_items() const noexcept { return array_; }
const std::vector<std::string>& Json::object_keys() const noexcept { return object_keys_; }
const std::vector<Json>& Json::object_values() const noexcept { return object_values_; }

Json& Json::set(std::string key, Json value) {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    object_keys_.clear();
    object_values_.clear();
  }
  for (std::size_t index = 0; index < object_keys_.size(); index += 1) {
    if (object_keys_[index] == key) {
      object_values_[index] = std::move(value);
      return *this;
    }
  }
  object_keys_.push_back(std::move(key));
  object_values_.push_back(std::move(value));
  return *this;
}

Json& Json::push_back(Json value) {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    array_.clear();
  }
  array_.push_back(std::move(value));
  return *this;
}

std::string json_escape(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const char raw : text) {
    const auto byte = static_cast<unsigned char>(raw);
    switch (raw) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (byte < 0x20U) {
        out += fmt::format("\\u{:04x}", static_cast<std::uint32_t>(byte));
      } else {
        out.push_back(raw);
      }
      break;
    }
  }
  return out;
}

namespace {

void dump_value(const Json& value, std::string& out, std::uint32_t indent, std::uint32_t depth) {
  const bool pretty = indent > 0U;
  switch (value.type()) {
  case Json::Type::Null:
    out += "null";
    break;
  case Json::Type::Bool:
    out += value.as_bool().value_or(false) ? "true" : "false";
    break;
  case Json::Type::Int:
    out += fmt::format("{}", value.as_int().value_or(0));
    break;
  case Json::Type::Double: {
    const double number = value.as_double().value_or(0.0);
    if (!std::isfinite(number)) {
      out += "null";
    } else {
      out += mhpc::detail::json_number(number);
    }
    break;
  }
  case Json::Type::String:
    out.push_back('"');
    out += json_escape(value.as_string().value_or(std::string_view{}));
    out.push_back('"');
    break;
  case Json::Type::Array: {
    const auto& items = value.array_items();
    if (items.empty()) {
      out += "[]";
      break;
    }
    out.push_back('[');
    for (std::size_t index = 0; index < items.size(); index += 1) {
      if (index != 0U) {
        out.push_back(',');
      }
      if (pretty) {
        out.push_back('\n');
        out.append(static_cast<std::size_t>(indent) * (static_cast<std::size_t>(depth) + 1U), ' ');
      }
      dump_value(items[index], out, indent, depth + 1U);
    }
    if (pretty) {
      out.push_back('\n');
      out.append(static_cast<std::size_t>(indent) * static_cast<std::size_t>(depth), ' ');
    }
    out.push_back(']');
    break;
  }
  case Json::Type::Object: {
    const auto& keys = value.object_keys();
    const auto& values = value.object_values();
    if (keys.empty()) {
      out += "{}";
      break;
    }
    out.push_back('{');
    for (std::size_t index = 0; index < keys.size(); index += 1) {
      if (index != 0U) {
        out.push_back(',');
      }
      if (pretty) {
        out.push_back('\n');
        out.append(static_cast<std::size_t>(indent) * (static_cast<std::size_t>(depth) + 1U), ' ');
      }
      out.push_back('"');
      out += json_escape(keys[index]);
      out.push_back('"');
      out.push_back(':');
      if (pretty) {
        out.push_back(' ');
      }
      dump_value(values[index], out, indent, depth + 1U);
    }
    if (pretty) {
      out.push_back('\n');
      out.append(static_cast<std::size_t>(indent) * static_cast<std::size_t>(depth), ' ');
    }
    out.push_back('}');
    break;
  }
  }
}

Result<Json> convert_element(simdjson::dom::element element);

Result<Json> convert_object(simdjson::dom::element element) {
  simdjson::dom::object object;
  const simdjson::error_code error = element.get_object().get(object);
  if (error != simdjson::SUCCESS) {
    return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
  }
  Json result = Json::object();
  for (const auto field : object) {
    Result<Json> converted = convert_element(field.value);
    if (!converted) {
      return converted.error();
    }
    result.set(std::string(field.key), std::move(*converted));
  }
  return result;
}

Result<Json> convert_array(simdjson::dom::element element) {
  simdjson::dom::array array;
  const simdjson::error_code error = element.get_array().get(array);
  if (error != simdjson::SUCCESS) {
    return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
  }
  Json result = Json::array();
  for (const auto item : array) {
    Result<Json> converted = convert_element(item);
    if (!converted) {
      return converted.error();
    }
    result.push_back(std::move(*converted));
  }
  return result;
}

Result<Json> convert_element(simdjson::dom::element element) {
  if (element.is_null()) {
    return Json::null();
  }
  if (element.is_bool()) {
    bool value = false;
    const simdjson::error_code error = element.get_bool().get(value);
    if (error != simdjson::SUCCESS) {
      return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
    }
    return Json::boolean(value);
  }
  if (element.is_int64()) {
    std::int64_t value = 0;
    const simdjson::error_code error = element.get_int64().get(value);
    if (error != simdjson::SUCCESS) {
      return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
    }
    return Json::integer(value);
  }
  if (element.is_uint64()) {
    std::uint64_t value = 0;
    const simdjson::error_code error = element.get_uint64().get(value);
    if (error != simdjson::SUCCESS) {
      return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
    }
    if (value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return Json::integer(static_cast<std::int64_t>(value));
    }
    return Json::real(static_cast<double>(value));
  }
  if (element.is_double()) {
    double value = 0.0;
    const simdjson::error_code error = element.get_double().get(value);
    if (error != simdjson::SUCCESS) {
      return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
    }
    return Json::real(value);
  }
  if (element.is_string()) {
    std::string_view value;
    const simdjson::error_code error = element.get_string().get(value);
    if (error != simdjson::SUCCESS) {
      return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
    }
    return Json::string(std::string(value));
  }
  if (element.is_array()) {
    return convert_array(element);
  }
  if (element.is_object()) {
    return convert_object(element);
  }
  return make_error(ErrorOpcode::ProtocolError, "unsupported JSON element");
}

} // namespace

std::string Json::dump() const {
  std::string out;
  dump_value(*this, out, 0U, 0U);
  return out;
}

std::string Json::dump(std::uint32_t indent) const {
  std::string out;
  dump_value(*this, out, indent, 0U);
  return out;
}

Result<Json> json_parse(std::string_view text) {
  const simdjson::padded_string padded{text};
  simdjson::dom::parser parser;
  simdjson::dom::element element;
  const simdjson::error_code error = parser.parse(padded).get(element);
  if (error != simdjson::SUCCESS) {
    return make_error(ErrorOpcode::ProtocolError, simdjson::error_message(error));
  }
  return convert_element(element);
}

} // namespace mhpc
