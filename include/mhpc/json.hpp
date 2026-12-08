#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mhpc/error.hpp>

namespace mhpc {

/// A small, copyable JSON value used by the MCP and RPC layers. Parsing is done
/// with simdjson (see json_parse); serialization is implemented here so the
/// process never relies on an exception-throwing builder.
class Json {
public:
  enum class Type : std::uint8_t {
    Null = 0,
    Bool = 1,
    Int = 2,
    Double = 3,
    String = 4,
    Array = 5,
    Object = 6,
  };

  Json() = default;

  [[nodiscard]] static Json null();
  [[nodiscard]] static Json boolean(bool value);
  [[nodiscard]] static Json integer(std::int64_t value);
  [[nodiscard]] static Json real(double value);
  [[nodiscard]] static Json string(std::string value);
  [[nodiscard]] static Json array();
  [[nodiscard]] static Json object();

  [[nodiscard]] Type type() const noexcept;
  [[nodiscard]] bool is_null() const noexcept;
  [[nodiscard]] bool is_object() const noexcept;
  [[nodiscard]] bool is_array() const noexcept;
  [[nodiscard]] bool is_string() const noexcept;
  [[nodiscard]] bool is_bool() const noexcept;
  [[nodiscard]] bool is_number() const noexcept;

  [[nodiscard]] std::optional<std::string_view> as_string() const noexcept;
  [[nodiscard]] std::optional<bool> as_bool() const noexcept;
  [[nodiscard]] std::optional<std::int64_t> as_int() const noexcept;
  [[nodiscard]] std::optional<double> as_double() const noexcept;

  /// Object field lookup; returns nullptr when absent or when this is not an
  /// object.
  [[nodiscard]] const Json* find(std::string_view key) const noexcept;

  /// Object field accessors with defaults, for request parsing.
  [[nodiscard]] std::optional<std::string_view> string_at(std::string_view key) const noexcept;
  [[nodiscard]] std::optional<std::int64_t> int_at(std::string_view key) const noexcept;
  [[nodiscard]] std::optional<bool> bool_at(std::string_view key) const noexcept;

  [[nodiscard]] const std::vector<Json>& array_items() const noexcept;
  [[nodiscard]] const std::vector<std::string>& object_keys() const noexcept;
  [[nodiscard]] const std::vector<Json>& object_values() const noexcept;

  /// Sets (or replaces) an object field; turns the value into an object.
  Json& set(std::string key, Json value);

  /// Appends to an array; turns the value into an array.
  Json& push_back(Json value);

  /// Serializes with a stable field order and JSON string escaping.
  [[nodiscard]] std::string dump() const;
  [[nodiscard]] std::string dump(std::uint32_t indent) const;

private:
  Type type_ = Type::Null;
  bool bool_ = false;
  std::int64_t int_ = 0;
  double double_ = 0.0;
  std::string string_;
  std::vector<Json> array_;
  std::vector<std::string> object_keys_;
  std::vector<Json> object_values_;
};

/// Parses a UTF-8 JSON document with simdjson; never throws.
[[nodiscard]] Result<Json> json_parse(std::string_view text);

/// Escapes a JSON string body (without the surrounding quotes).
[[nodiscard]] std::string json_escape(std::string_view text);

} // namespace mhpc
