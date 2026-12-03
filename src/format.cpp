#include "format.h"

#include <cmath>
#include <cstdio>
#include <sstream>

namespace qc {

namespace {
// Display width in characters, counting each UTF-8 code point once.
size_t displayWidth(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s)
    if ((c & 0xC0) != 0x80) ++n;
  return n;
}
}  // namespace

std::string formatTable(const QueryResult& r) {
  if (!r.hasRows()) return r.message + "\n";
  std::vector<size_t> width;
  for (const auto& c : r.columns) width.push_back(displayWidth(c));
  std::vector<std::vector<std::string>> cells;
  for (const Row& row : r.rows) {
    std::vector<std::string> line;
    for (size_t i = 0; i < row.size(); ++i) {
      line.push_back(row[i].toString());
      width[i] = std::max(width[i], displayWidth(line.back()));
    }
    cells.push_back(std::move(line));
  }
  std::ostringstream os;
  auto rule = [&] {
    os << '+';
    for (size_t w : width) os << std::string(w + 2, '-') << '+';
    os << '\n';
  };
  auto line = [&](const std::vector<std::string>& v) {
    os << '|';
    for (size_t i = 0; i < v.size(); ++i) os << ' ' << v[i] << std::string(width[i] - displayWidth(v[i]) + 1, ' ') << '|';
    os << '\n';
  };
  rule();
  line(r.columns);
  rule();
  for (const auto& c : cells) line(c);
  rule();
  os << '(' << r.rows.size() << (r.rows.size() == 1 ? " row" : " rows");
  if (r.truncated) os << ", truncated";
  os << ")\n";
  return os.str();
}

std::string jsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

namespace {
std::string valueJson(const Value& v) {
  switch (v.type()) {
    case Type::Null: return "null";
    case Type::Integer: return std::to_string(v.asInt());
    case Type::Real: return std::isfinite(v.asReal()) ? v.toString() : "null";
    case Type::Text: return "\"" + jsonEscape(v.asText()) + "\"";
  }
  return "null";
}
}  // namespace

std::string resultToJson(const QueryResult& r) {
  std::string out = "{\"columns\":[";
  for (size_t i = 0; i < r.columns.size(); ++i) out += (i ? ",\"" : "\"") + jsonEscape(r.columns[i]) + "\"";
  out += "],\"rows\":[";
  for (size_t i = 0; i < r.rows.size(); ++i) {
    out += i ? ",[" : "[";
    for (size_t j = 0; j < r.rows[i].size(); ++j) out += (j ? "," : "") + valueJson(r.rows[i][j]);
    out += "]";
  }
  out += "],\"message\":\"" + jsonEscape(r.message) + "\",\"rowsAffected\":" + std::to_string(r.rowsAffected) +
         ",\"truncated\":" + (r.truncated ? "true" : "false") + "}";
  return out;
}

}  // namespace qc
