// format.h - renders query results as an ASCII table or JSON.
#pragma once

#include <string>

#include "executor.h"

namespace qc {

// +----+-------+
// | id | name  |
// +----+-------+
// | 1  | alice |
// +----+-------+
// (1 row)
std::string formatTable(const QueryResult& r);

// Escapes a string for inclusion inside a JSON string literal.
std::string jsonEscape(const std::string& s);

// {"columns":[...],"rows":[[...]],"message":"...","rowsAffected":n,"truncated":false}
std::string resultToJson(const QueryResult& r);

}  // namespace qc
