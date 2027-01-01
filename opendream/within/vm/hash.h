// MD5 and SHA-1 of a byte string as lower-case hex, for md5() and sha1().
#pragma once

#include <string>
#include <string_view>

namespace within::vm {

std::string md5Hex(std::string_view data);
std::string sha1Hex(std::string_view data);

}  // namespace within::vm
