#pragma once
#include <map>
#include <optional>
#include <string>

// A missing value is a tombstone. An empty string is a live value.
using Value = std::optional<std::string>;
using MemTable = std::map<std::string, Value>;
