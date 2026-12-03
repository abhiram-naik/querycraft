// value.h - the runtime value type (NULL / INTEGER / REAL / TEXT) and row encoding.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace qc {

// Every user-facing failure (syntax error, unknown table, constraint
// violation, ...) is reported as a DbError so the REPL can print it and carry on.
class DbError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

enum class Type : uint8_t { Null = 0, Integer = 1, Real = 2, Text = 3 };

std::string typeName(Type t);

class Value {
 public:
  Value() = default;  // NULL
  static Value null() { return Value(); }
  static Value integer(int64_t v) { Value x; x.v_ = v; return x; }
  static Value real(double v) { Value x; x.v_ = v; return x; }
  static Value text(std::string v) { Value x; x.v_ = std::move(v); return x; }

  Type type() const { return static_cast<Type>(v_.index()); }
  bool isNull() const { return type() == Type::Null; }
  bool isNumeric() const { return type() == Type::Integer || type() == Type::Real; }

  int64_t asInt() const { return std::get<int64_t>(v_); }
  double asReal() const { return std::get<double>(v_); }
  const std::string& asText() const { return std::get<std::string>(v_); }

  // INTEGER or REAL widened to double. Precondition: isNumeric().
  double toDouble() const;

  // Human readable form used by the REPL ("NULL", "42", "3.5", "alice").
  std::string toString() const;

  // Total order used by ORDER BY, MIN/MAX and comparisons:
  //   NULL < numbers (compared numerically) < TEXT (compared bytewise).
  // Returns <0, 0 or >0.
  int compare(const Value& other) const;

  bool operator==(const Value& o) const { return compare(o) == 0; }
  bool operator!=(const Value& o) const { return compare(o) != 0; }
  bool operator<(const Value& o) const { return compare(o) < 0; }

 private:
  // Index order must match the Type enum.
  std::variant<std::monostate, int64_t, double, std::string> v_;
};

using Row = std::vector<Value>;

// Compact binary row format stored in heap pages:
//   u16 column count, then per value: u8 type tag + payload
//   (INTEGER/REAL: 8 bytes, TEXT: u32 length + bytes, NULL: nothing).
std::string encodeRow(const Row& row);
Row decodeRow(std::string_view bytes);

}  // namespace qc
