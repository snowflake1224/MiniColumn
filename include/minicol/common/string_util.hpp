#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace minicol {

std::string to_lower(std::string_view s);
std::string to_upper(std::string_view s);
bool iequals(std::string_view a, std::string_view b);
std::string_view trim(std::string_view s);
std::vector<std::string> split(std::string_view s, char delimiter);

}  // namespace minicol
