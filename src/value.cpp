#include "value.h"

#include <cmath>
#include <cstring>
#include <sstream>

namespace qc {

std::string typeName(Type t) {
  switch (t) {
    case Type::Null: return "NULL";
    case Type::Integer: return "INTEGER";
    case Type::Real: return "REAL";
    case Type::Text: return "TEXT";
  }
  return "?";
}

double Value::toDouble() const {
  if (type() == Type::Integer) return static_cast<double>(asInt());
  return asReal();
}

std::string Value::toString() const {
  switch (type()) {
    case Type::Null: return "NULL";
    case Type::Integer: return std::to_string(asInt());
    case Type::Real: {
      double d = asReal();
      if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 1e15) {
        std::ostringstream os;
        os.precision(1);
        os << std::fixed << d;  // keep a ".0" so REALs stay recognisable
        return os.str();
      }
      std::ostringstream os;
      os.precision(15);
      os << d;
      return os.str();
    }
    case Type::Text: return asText();
  }
  return "";
}

static int rank(Type t) {
  switch (t) {
    case Type::Null: return 0;
    case Type::Integer:
    case Type::Real: return 1;
    case Type::Text: return 2;
  }
  return 3;
}

int Value::compare(const Value& o) const {
  int ra = rank(type()), rb = rank(o.type());
  if (ra != rb) return ra < rb ? -1 : 1;
  switch (ra) {
    case 0: return 0;  // NULL == NULL for ordering purposes
    case 1: {
      if (type() == Type::Integer && o.type() == Type::Integer) {
        return asInt() < o.asInt() ? -1 : (asInt() > o.asInt() ? 1 : 0);
      }
      double a = toDouble(), b = o.toDouble();
      return a < b ? -1 : (a > b ? 1 : 0);
    }
    default: {
      int c = asText().compare(o.asText());
      return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
  }
}

// ---------------------------------------------------------------- encoding

namespace {

template <typename T>
void put(std::string& out, T v) {
  char buf[sizeof(T)];
  std::memcpy(buf, &v, sizeof(T));
  out.append(buf, sizeof(T));
}

template <typename T>
T take(std::string_view bytes, size_t& pos) {
  if (pos + sizeof(T) > bytes.size()) throw DbError("corrupt row: truncated");
  T v;
  std::memcpy(&v, bytes.data() + pos, sizeof(T));
  pos += sizeof(T);
  return v;
}

}  // namespace

std::string encodeRow(const Row& row) {
  std::string out;
  put<uint16_t>(out, static_cast<uint16_t>(row.size()));
  for (const Value& v : row) {
    out.push_back(static_cast<char>(v.type()));
    switch (v.type()) {
      case Type::Null: break;
      case Type::Integer: put<int64_t>(out, v.asInt()); break;
      case Type::Real: put<double>(out, v.asReal()); break;
      case Type::Text:
        put<uint32_t>(out, static_cast<uint32_t>(v.asText().size()));
        out += v.asText();
        break;
    }
  }
  return out;
}

Row decodeRow(std::string_view bytes) {
  size_t pos = 0;
  uint16_t n = take<uint16_t>(bytes, pos);
  Row row;
  row.reserve(n);
  for (uint16_t i = 0; i < n; ++i) {
    auto tag = static_cast<Type>(take<uint8_t>(bytes, pos));
    switch (tag) {
      case Type::Null: row.push_back(Value::null()); break;
      case Type::Integer: row.push_back(Value::integer(take<int64_t>(bytes, pos))); break;
      case Type::Real: row.push_back(Value::real(take<double>(bytes, pos))); break;
      case Type::Text: {
        uint32_t len = take<uint32_t>(bytes, pos);
        if (pos + len > bytes.size()) throw DbError("corrupt row: bad text length");
        row.push_back(Value::text(std::string(bytes.substr(pos, len))));
        pos += len;
        break;
      }
      default: throw DbError("corrupt row: unknown type tag");
    }
  }
  return row;
}

}  // namespace qc
